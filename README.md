# SBPIPE -- Linux Character Device Driver

## 1. Giới thiệu

SBPIPE là Linux kernel module cài đặt hai thiết bị ký tự độc lập:

-   `/dev/sbpipe0`
-   `/dev/sbpipe1`

Mỗi thiết bị sử dụng một bộ đệm vòng (ring buffer) riêng. Driver hỗ trợ
đọc/ghi, chế độ blocking và non-blocking, `poll()`, đồng bộ truy cập và
kiểm tra lỗi con trỏ người dùng.

Dự án gồm mã nguồn driver, Makefile, chương trình kiểm thử và script tự
động chạy kiểm thử.

## 2. Cấu trúc thư mục

``` text
sbpipe_project/
├── sbpipe.c
├── Makefile
├── tests/
│   ├── test_sbpipe.c
│   └── run_tests.sh
└── README.md
```

Các file sinh ra khi biên dịch, ví dụ `sbpipe.ko`, `*.o`,
`Module.symvers` và `modules.order`, không bắt buộc phải đưa vào Git
repository.

## 3. Yêu cầu

-   Linux x86-64 hoặc nền tảng Linux phù hợp với kernel module.
-   Bộ mã nguồn hoặc thư mục build của kernel đang chạy trên máy kiểm
    thử.
-   `gcc`, `make` và header phát triển kernel tương ứng.
-   Quyền `sudo` để nạp/gỡ kernel module và truy cập thiết bị.

**Quan trọng:** Kernel module phải được biên dịch cho đúng phiên bản/cấu
hình kernel sẽ dùng để chạy. Không dùng module biên dịch cho một kernel
khác.

## 4. Biên dịch driver

Từ thư mục gốc của repository:

``` bash
make KDIR=/path/to/kernel/build
```

Thay `/path/to/kernel/build` bằng đường dẫn tới cây mã nguồn/thư mục
build kernel phù hợp.

Ví dụ trong môi trường lab:

``` bash
make KDIR=/home/quan/linux-5.15.163
```

Sau khi biên dịch thành công, kiểm tra file module:

``` bash
ls -lh sbpipe.ko
```

Nếu cần biên dịch lại từ đầu:

``` bash
make clean KDIR=/home/quan/linux-5.15.163
make KDIR=/home/quan/linux-5.15.163
```

## 5. Nạp driver và kiểm tra thiết bị

Nạp module (có thể chỉ định dung lượng bộ đệm bằng tham số `capacity`):

``` bash
sudo insmod sbpipe.ko
```

Ví dụ đặt dung lượng bộ đệm là 128 byte:

``` bash
sudo insmod sbpipe.ko capacity=128
```

Kiểm tra module và thiết bị:

``` bash
lsmod | grep sbpipe
ls -l /dev/sbpipe0 /dev/sbpipe1
dmesg | tail -n 20
```

Driver tạo hai node thiết bị khi nạp thành công. Nếu không thấy các
node, kiểm tra thông báo kernel bằng `dmesg`.

## 6. Biên dịch chương trình kiểm thử

Từ thư mục gốc repository:

``` bash
gcc -Wall -Wextra -O2 -pthread \
    -o tests/test_sbpipe tests/test_sbpipe.c
```

Kiểm tra file thực thi:

``` bash
ls -lh tests/test_sbpipe
```

## 7. Chạy bộ kiểm thử

Đảm bảo module đã được nạp và hai thiết bị `/dev/sbpipe0`,
`/dev/sbpipe1` tồn tại.

Chạy script từ thư mục `tests`:

``` bash
cd tests
sudo ./run_tests.sh
```

Nếu script chưa có quyền thực thi:

``` bash
chmod +x run_tests.sh
sudo ./run_tests.sh
```

Script sẽ kiểm tra quyền root, sự tồn tại của hai node thiết bị và
chương trình kiểm thử; sau đó chạy `test_sbpipe` và lưu log vào thư mục
`tests/logs/`. Mã thoát bằng `0` thể hiện chương trình kiểm thử thành
công; mã khác `0` thể hiện có lỗi hoặc không thể chạy kiểm thử.

Có thể chạy trực tiếp chương trình kiểm thử thay vì dùng script:

``` bash
cd tests
sudo ./test_sbpipe
```

## 8. Gỡ driver

Đóng chương trình và bảo đảm không còn tiến trình nào đang mở thiết bị.
Sau đó chạy:

``` bash
sudo rmmod sbpipe
```

Kiểm tra module đã được gỡ:

``` bash
lsmod | grep sbpipe
```

Kiểm tra log kernel:

``` bash
dmesg | tail -n 20
```

Nếu `rmmod` báo module đang được sử dụng, hãy đóng các chương
trình/terminal đang giữ file descriptor của `/dev/sbpipe0` hoặc
`/dev/sbpipe1`, rồi thử lại.

## 9. Nội dung kiểm thử

Bộ test kiểm tra các nhóm chức năng chính:

-   Mở hai thiết bị và kiểm tra tính độc lập.
-   Đọc/ghi dữ liệu, thứ tự FIFO và xử lý vòng đệm.
-   Hành vi `lseek()` không được hỗ trợ.
-   Đọc/ghi non-blocking khi bộ đệm rỗng/đầy.
-   Khả năng thông báo sẵn sàng qua `poll()`.
-   Đọc/ghi blocking và đánh thức tiến trình đang chờ.
-   Xử lý con trỏ người dùng không hợp lệ (`EFAULT`).
-   Tính nguyên tử của các lần ghi nhỏ theo đặc tả.
-   Ngăn gỡ module khi thiết bị vẫn đang được mở.
-   Kiểm thử đồng thời/stress với nhiều luồng đọc và ghi.

Kết quả chi tiết được in ra terminal và được script lưu thành file log.

## 10. Lưu ý khi nộp bài

Repository cần chứa tối thiểu:

-   `sbpipe.c`: mã nguồn driver.
-   `Makefile`: hướng dẫn biên dịch kernel module.
-   `tests/test_sbpipe.c`: mã nguồn bộ kiểm thử.
-   `tests/run_tests.sh`: script chạy kiểm thử.
-   `README.md`: hướng dẫn biên dịch, nạp, chạy test và gỡ driver.

Khi nộp bài, đính kèm đường dẫn Git repository. Báo cáo PDF cần trình
bày kết quả thực nghiệm và log kiểm thử theo yêu cầu đề bài. Không đưa
các file nhị phân hoặc file build tạm vào Git nếu giảng viên không yêu
cầu.
