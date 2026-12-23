
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/wait.h>
#include <linux/poll.h>
#include <linux/version.h>
#include <linux/string.h>

#define DRIVER_NAME       "sbpipe"
#define DEVICE_COUNT      2
#define DEFAULT_CAPACITY  4096
#define MAX_ATOMIC_WRITE  64

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Quan");
MODULE_DESCRIPTION("Concurrent Pipe-like Character Device Driver");
MODULE_VERSION("1.0");

/* Module parameter */
static unsigned int capacity = DEFAULT_CAPACITY;

module_param(capacity, uint, 0444);
MODULE_PARM_DESC(capacity, "Ring buffer capacity");

/* Device structure */
struct sbpipe_device {
    struct cdev cdev;
    dev_t devt;

    char *buffer;

    unsigned int capacity;
    unsigned int head;
    unsigned int tail;
    unsigned int count;
    unsigned int writers;

    struct mutex lock;

    wait_queue_head_t read_wq;
    wait_queue_head_t write_wq;
};

static struct sbpipe_device devices[DEVICE_COUNT];

static dev_t first_devt;
static struct class *sbpipe_class;

/* Open device */
static int sbpipe_open(struct inode *inode, struct file *file)
{
    struct sbpipe_device *dev;
    int ret;

    dev = container_of(inode->i_cdev,
                       struct sbpipe_device, cdev);

    ret = stream_open(inode, file);
    if (ret)
        return ret;

    file->private_data = dev;

    if (file->f_mode & FMODE_WRITE) {
        mutex_lock(&dev->lock);
        WRITE_ONCE(dev->writers, dev->writers + 1);
        mutex_unlock(&dev->lock);
    }

    return 0;
}

/* Release device */
static int sbpipe_release(struct inode *inode, struct file *file)
{
    struct sbpipe_device *dev = file->private_data;

    if (file->f_mode & FMODE_WRITE) {
        mutex_lock(&dev->lock);

        if (dev->writers > 0)
            WRITE_ONCE(dev->writers, dev->writers - 1);

        mutex_unlock(&dev->lock);

        wake_up_interruptible_all(&dev->read_wq);
    }

    return 0;
}

/* Read data */
static ssize_t sbpipe_read(struct file *file,
                           char __user *user_buf,
                           size_t len,
                           loff_t *offset)
{
    struct sbpipe_device *dev = file->private_data;
    size_t to_read;
    size_t first_part;

    if (len == 0)
        return 0;

    while (1) {
        mutex_lock(&dev->lock);

        if (dev->count > 0) {
            to_read = min_t(size_t, len, dev->count);

            first_part = min_t(size_t, to_read,
                               dev->capacity - dev->head);

            if (copy_to_user(user_buf,
                             dev->buffer + dev->head,
                             first_part)) {
                mutex_unlock(&dev->lock);
                return -EFAULT;
            }

            if (to_read > first_part) {
                if (copy_to_user(user_buf + first_part,
                                 dev->buffer,
                                 to_read - first_part)) {
                    mutex_unlock(&dev->lock);
                    return -EFAULT;
                }
            }

            dev->head = (dev->head + to_read) % dev->capacity;
            WRITE_ONCE(dev->count, dev->count - to_read);

            mutex_unlock(&dev->lock);

            wake_up_interruptible(&dev->write_wq);

            return to_read;
        }

        /* Empty buffer and no writers: EOF */
        if (dev->writers == 0) {
            mutex_unlock(&dev->lock);
            return 0;
        }

        mutex_unlock(&dev->lock);

        /* Non-blocking read */
        if (file->f_flags & O_NONBLOCK)
            return -EAGAIN;

        /* Wait until data arrives or all writers close */
        if (wait_event_interruptible(
                dev->read_wq,
                READ_ONCE(dev->count) > 0 ||
                READ_ONCE(dev->writers) == 0))
            return -ERESTARTSYS;
    }
}

/* Write data */
static ssize_t sbpipe_write(struct file *file,
                            const char __user *user_buf,
                            size_t len,
                            loff_t *offset)
{
    struct sbpipe_device *dev = file->private_data;

    size_t written = 0;
    size_t chunk;
    size_t first_part;
    size_t free_space;

    bool atomic_write = (len <= MAX_ATOMIC_WRITE);

    if (len == 0)
        return 0;

    while (written < len) {
        mutex_lock(&dev->lock);

        free_space = dev->capacity - dev->count;

        /* Atomic write: wait for enough space */
        if (atomic_write && free_space < len) {
            mutex_unlock(&dev->lock);

            if (file->f_flags & O_NONBLOCK)
                return written ? written : -EAGAIN;

            if (wait_event_interruptible(
                    dev->write_wq,
                    dev->capacity - READ_ONCE(dev->count) >= len))
                return written ? written : -ERESTARTSYS;

            continue;
        }

        /* Buffer full */
        if (free_space == 0) {
            mutex_unlock(&dev->lock);

            if (file->f_flags & O_NONBLOCK)
                return written ? written : -EAGAIN;

            if (wait_event_interruptible(
                    dev->write_wq,
                    READ_ONCE(dev->count) < dev->capacity))
                return written ? written : -ERESTARTSYS;

            continue;
        }

        if (atomic_write)
            chunk = len;
        else
            chunk = min_t(size_t, len - written, free_space);

        first_part = min_t(size_t, chunk,
                           dev->capacity - dev->tail);

        if (copy_from_user(dev->buffer + dev->tail,
                           user_buf + written,
                           first_part)) {
            mutex_unlock(&dev->lock);
            return written ? written : -EFAULT;
        }

        if (chunk > first_part) {
            if (copy_from_user(dev->buffer,
                               user_buf + written + first_part,
                               chunk - first_part)) {
                mutex_unlock(&dev->lock);
                return written ? written : -EFAULT;
            }
        }

        dev->tail = (dev->tail + chunk) % dev->capacity;

        WRITE_ONCE(dev->count, dev->count + chunk);

        written += chunk;

        mutex_unlock(&dev->lock);

        wake_up_interruptible(&dev->read_wq);

        if (atomic_write)
            break;

        /* Non-blocking write returns available data */
        if (file->f_flags & O_NONBLOCK)
            break;
    }

    return written;
}

/* Poll support */
static __poll_t sbpipe_poll(struct file *file,
                            poll_table *wait)
{
    struct sbpipe_device *dev = file->private_data;
    __poll_t mask = 0;

    poll_wait(file, &dev->read_wq, wait);
    poll_wait(file, &dev->write_wq, wait);

    mutex_lock(&dev->lock);

    if (dev->count > 0)
        mask |= EPOLLIN | EPOLLRDNORM;

    if (dev->count < dev->capacity)
        mask |= EPOLLOUT | EPOLLWRNORM;

    if (dev->writers == 0)
        mask |= EPOLLHUP;

    mutex_unlock(&dev->lock);

    return mask;
}

/* File operations */
static const struct file_operations sbpipe_fops = {
    .owner          = THIS_MODULE,
    .open           = sbpipe_open,
    .release        = sbpipe_release,
    .read           = sbpipe_read,
    .write          = sbpipe_write,
    .poll           = sbpipe_poll,
    .llseek         = no_llseek,
};

/* Initialize module */
static int __init sbpipe_init(void)
{
    int ret;
    int i;
    dev_t devno;
    struct device *device;

    if (capacity < 64 || capacity > (16 * 1024 * 1024)) {
        pr_err(DRIVER_NAME ": invalid capacity\n");
        return -EINVAL;
    }

    /* Allocate device numbers */
    ret = alloc_chrdev_region(&first_devt, 0,
                              DEVICE_COUNT, DRIVER_NAME);

    if (ret < 0) {
        pr_err(DRIVER_NAME ": cannot allocate device numbers\n");
        return ret;
    }

    /* Create device class */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
    sbpipe_class = class_create(DRIVER_NAME);
#else
    sbpipe_class = class_create(THIS_MODULE, DRIVER_NAME);
#endif

    if (IS_ERR(sbpipe_class)) {
        ret = PTR_ERR(sbpipe_class);
        unregister_chrdev_region(first_devt, DEVICE_COUNT);
        return ret;
    }

    /* Initialize two independent devices */
    for (i = 0; i < DEVICE_COUNT; i++) {
        struct sbpipe_device *dev = &devices[i];

        memset(dev, 0, sizeof(*dev));

        dev->capacity = capacity;

        /* Allocate ring buffer */
        dev->buffer = vmalloc(dev->capacity);

        if (!dev->buffer) {
            ret = -ENOMEM;
            goto error;
        }

        dev->head = 0;
        dev->tail = 0;
        dev->count = 0;
        dev->writers = 0;

        mutex_init(&dev->lock);

        init_waitqueue_head(&dev->read_wq);
        init_waitqueue_head(&dev->write_wq);

        devno = MKDEV(MAJOR(first_devt),
                      MINOR(first_devt) + i);

        dev->devt = devno;

        /* Initialize character device */
        cdev_init(&dev->cdev, &sbpipe_fops);
        dev->cdev.owner = THIS_MODULE;

        ret = cdev_add(&dev->cdev, devno, 1);

        if (ret < 0) {
            vfree(dev->buffer);
            dev->buffer = NULL;
            goto error;
        }

        /* Create /dev/sbpipe0 and /dev/sbpipe1 */
        device = device_create(sbpipe_class,
                               NULL,
                               devno,
                               NULL,
                               DRIVER_NAME "%d",
                               i);

        if (IS_ERR(device)) {
            ret = PTR_ERR(device);

            cdev_del(&dev->cdev);
            vfree(dev->buffer);
            dev->buffer = NULL;

            goto error;
        }

        pr_info(DRIVER_NAME ": created /dev/sbpipe%d\n", i);
    }

    pr_info(DRIVER_NAME
            ": loaded successfully, capacity=%u\n",
            capacity);

    return 0;

error:
    while (--i >= 0) {
        device_destroy(sbpipe_class, devices[i].devt);

        cdev_del(&devices[i].cdev);

        vfree(devices[i].buffer);
        devices[i].buffer = NULL;
    }

    class_destroy(sbpipe_class);

    unregister_chrdev_region(first_devt, DEVICE_COUNT);

    pr_err(DRIVER_NAME ": initialization failed\n");

    return ret;
}

/* Cleanup module */
static void __exit sbpipe_exit(void)
{
    int i;

    for (i = 0; i < DEVICE_COUNT; i++) {
        device_destroy(sbpipe_class, devices[i].devt);

        cdev_del(&devices[i].cdev);

        vfree(devices[i].buffer);
        devices[i].buffer = NULL;
    }

    class_destroy(sbpipe_class);

    unregister_chrdev_region(first_devt, DEVICE_COUNT);

    pr_info(DRIVER_NAME ": unloaded successfully\n");
}

module_init(sbpipe_init);
module_exit(sbpipe_exit);

