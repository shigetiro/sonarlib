// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: dolphin_os.h must be valid C. */
#include <sonar/kit/dolphin_os/dolphin_os.h>

int sl_test_dolphin_os_c(void);

int sl_test_dolphin_os_c(void) {
    sl_dolphin_os_message_queue queue = {.msg_count = 0};
    void* message = NULL;
    /* Never initialized, so every call fails without touching core os. */
    if (sl_dolphin_os_queue_send(&queue, NULL, SL_DOLPHIN_OS_MESSAGE_NOBLOCK) != 0)
        return 1;
    if (sl_dolphin_os_queue_receive(&queue, &message, SL_DOLPHIN_OS_MESSAGE_NOBLOCK) != 0)
        return 2;
    if (sl_dolphin_os_queue_handle(&queue).id != 0)
        return 3;
    /* Never bound, so the queries answer without core os. */
    {
        int thread = 0;
        if (sl_dolphin_os_thread_state(&thread) != 0 || !sl_dolphin_os_thread_is_terminated(&thread))
            return 4;
        if (sl_dolphin_os_thread_priority(&thread) != -1 || sl_dolphin_os_thread_resume(&thread) != -1)
            return 5;
    }
    return 0;
}
