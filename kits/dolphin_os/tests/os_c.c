/* Compiled as C11: os.h must be valid C. */
#include <sonar/dolphin_os/os.h>

int sl_test_dolphin_os_c(void);

int sl_test_dolphin_os_c(void) {
    sl_dolphin_os_message_queue queue = {.msg_count = 0};
    void* message = NULL;
    /* Never initialized, so every call fails without touching core os. */
    if (sl_dolphin_os_queue_send(&queue, NULL, SL_DOLPHIN_OS_MESSAGE_NOBLOCK) != 0)
        return 1;
    if (sl_dolphin_os_queue_receive(&queue, &message, SL_DOLPHIN_OS_MESSAGE_NOBLOCK) != 0)
        return 2;
    return sl_dolphin_os_queue_handle(&queue).id == 0 ? 0 : 3;
}
