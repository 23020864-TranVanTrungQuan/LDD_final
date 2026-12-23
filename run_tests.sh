#!/bin/bash

# run_tests.sh - SBPIPE test runner

DEVICE0="/dev/sbpipe0"
DEVICE1="/dev/sbpipe1"
TEST_PROGRAM="./test_sbpipe"
LOG_DIR="logs"

echo "======================================"
echo "       SBPIPE AUTOMATED TEST RUNNER   "
echo "======================================"

# Create log directory
mkdir -p "$LOG_DIR"

LOG_FILE="$LOG_DIR/test_$(date +%Y%m%d_%H%M%S).log"

echo "[INFO] Test started at: $(date)" | tee "$LOG_FILE"

# Check root permission
if [ "$EUID" -ne 0 ]; then
    echo "[ERROR] Please run with sudo."
    echo "Example: sudo ./run_tests.sh"
    exit 1
fi

# Check device nodes
if [ ! -e "$DEVICE0" ] || [ ! -e "$DEVICE1" ]; then
    echo "[ERROR] Device nodes not found."
    echo "[INFO] Make sure the sbpipe module is loaded."
    exit 1
fi

# Check test program
if [ ! -x "$TEST_PROGRAM" ]; then
    echo "[ERROR] Test program not found or not executable."
    echo "[INFO] Run: gcc -Wall -Wextra -O2 -o test_sbpipe test_sbpipe.c"
    exit 1
fi

echo "[INFO] Device nodes found." | tee -a "$LOG_FILE"
echo "[INFO] Running test program..." | tee -a "$LOG_FILE"

"$TEST_PROGRAM" 2>&1 | tee -a "$LOG_FILE"
TEST_RESULT=${PIPESTATUS[0]}

echo "" | tee -a "$LOG_FILE"
echo "[INFO] Test finished at: $(date)" | tee -a "$LOG_FILE"

if [ "$TEST_RESULT" -eq 0 ]; then
    echo "[SUCCESS] All tests passed." | tee -a "$LOG_FILE"
else
    echo "[FAILURE] Some tests failed." | tee -a "$LOG_FILE"
fi

echo "[INFO] Log saved to: $LOG_FILE"

exit "$TEST_RESULT"
