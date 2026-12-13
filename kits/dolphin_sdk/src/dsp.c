// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library DSP, the mailboxes and the task list, under its own names. What answers the mailboxes is the
   microcode a kit registered with sl_dolphin_sdk_set_dsp. It takes each mail as it is sent, so the mailbox to the DSP
   is never full, and its mails come back through its poll. A task mail, the DSP's 0xDCD1000x, goes to the SDK's task
   handler in interrupt context, as the DSP's interrupt delivered it: the handler runs the task's callbacks and answers
   as the SDK's does, and where the SDK sends the DSP another task's code, the microcode's add_task gets that task.
   Every other mail waits in the mailbox from the DSP for DSPCheckMailFromDSP and DSPReadMailFromDSP. The first task
   added is the microcode's add_task, as the SDK booted it. With no microcode the DSP takes no task and sends no mail: a
   task stays in its init state and its callbacks never run. */
#include "internal.h"

#include <sonar/os.h>

#include <stddef.h>
#include <stdint.h>

#define DSP_TASK_STATE_INIT 0u
#define DSP_TASK_STATE_RUN 1u
#define DSP_TASK_STATE_YIELD 2u
#define DSP_TASK_STATE_DONE 3u
#define DSP_TASK_FLAG_ATTACHED 1u
#define DSP_TASK_FLAG_CANCEL 2u
#define DSP_TASK_MAILS 8u
/* Mails taken from the microcode at one poll, at most: a bound on one that never stops sending. */
#define DSP_POLL_LIMIT 64

typedef sl_dolphin_sdk_dsp_task_info DSPTaskInfo;

/* void DSPInit(void) */
void DSPInit(void);
/* DSPTaskInfo* DSPAddTask(DSPTaskInfo* task) */
DSPTaskInfo* DSPAddTask(DSPTaskInfo* task);
/* void DSPSendMailToDSP(u32 mail) */
void DSPSendMailToDSP(uint32_t mail);
/* u32 DSPCheckMailToDSP(void) */
uint32_t DSPCheckMailToDSP(void);
/* u32 DSPCheckMailFromDSP(void) */
uint32_t DSPCheckMailFromDSP(void);
/* u32 DSPReadMailFromDSP(void) */
uint32_t DSPReadMailFromDSP(void);
/* void DSPAssertInt(void) */
void DSPAssertInt(void);
/* void __DSP_insert_task(DSPTaskInfo* task) */
void __DSP_insert_task(DSPTaskInfo* task);
/* void __DSP_remove_task(DSPTaskInfo* task) */
void __DSP_remove_task(DSPTaskInfo* task);
/* void __DSP_boot_task(DSPTaskInfo* task) */
void __DSP_boot_task(DSPTaskInfo* task);
/* void __DSP_exec_task(DSPTaskInfo* curr, DSPTaskInfo* next) */
void __DSP_exec_task(DSPTaskInfo* curr, DSPTaskInfo* next);

static const char* const log_module = "dsp";

static int initialized;
static DSPTaskInfo* first_task;
static DSPTaskInfo* last_task;
static DSPTaskInfo* curr_task;
/* The mailbox from the DSP: the last mail, and whether it is unread. */
static uint32_t mailbox;
static int mailbox_full;
/* Task mails waiting for the handler. */
static uint32_t task_mails[DSP_TASK_MAILS];
static uint32_t task_mail_head;
static uint32_t task_mail_count;
static sl_os_irq interrupt;
static int in_handler;
static int no_microcode_logged;
static int task_mails_lost_logged;
static int no_task_logged;

static int is_task_mail(uint32_t mail) { return (mail & 0xFFFFFFF0u) == 0xDCD10000u && (mail & 0xFu) <= 4u; }

/* Takes the microcode's mails while the mailbox from the DSP has room. */
static void poll_microcode(void) {
    const sl_dolphin_sdk_dsp* microcode = sl_dsdk_dsp();
    int i;
    if (microcode == NULL || microcode->mail_from_dsp == NULL)
        return;
    for (i = 0; i < DSP_POLL_LIMIT && !mailbox_full; ++i) {
        uint32_t mail = 0;
        int disabled;
        if (!microcode->mail_from_dsp(microcode->user, &mail))
            break;
        disabled = sl_os_irq_disable();
        if (!is_task_mail(mail)) {
            mailbox = mail;
            mailbox_full = 1;
        } else if (task_mail_count < DSP_TASK_MAILS) {
            task_mails[(task_mail_head + task_mail_count) % DSP_TASK_MAILS] = mail;
            task_mail_count++;
        } else if (!task_mails_lost_logged) {
            task_mails_lost_logged = 1;
            SL_ERROR(log_module, "the DSP sent more task mails than the handler took; 0x%08x is lost", (unsigned)mail);
        }
        sl_os_irq_restore(disabled);
    }
}

static void send(uint32_t mail) {
    const sl_dolphin_sdk_dsp* microcode = sl_dsdk_dsp();
    if (microcode != NULL && microcode->mail_to_dsp != NULL)
        microcode->mail_to_dsp(microcode->user, mail);
}

/* The DSP's run of a task: its code and data. */
static void run_task(const DSPTaskInfo* task) {
    const sl_dolphin_sdk_dsp* microcode = sl_dsdk_dsp();
    if (microcode != NULL && microcode->add_task != NULL && task != NULL)
        microcode->add_task(microcode->user, task->iram_mmem_addr, task->iram_length, task->dram_mmem_addr,
                            task->dram_length);
}

static void remove_task(DSPTaskInfo* task) {
    task->flags = 0;
    task->state = DSP_TASK_STATE_DONE;
    if (first_task == task) {
        if (task->next != NULL) {
            first_task = task->next;
            task->next->prev = NULL;
        } else
            first_task = last_task = curr_task = NULL;
        return;
    }
    if (last_task == task) {
        last_task = task->prev;
        task->prev->next = NULL;
        curr_task = first_task;
        return;
    }
    curr_task = task->next;
    task->prev->next = task->next;
    task->next->prev = task->prev;
}

static void insert_task(DSPTaskInfo* task) {
    DSPTaskInfo* temp;
    if (first_task == NULL) {
        curr_task = task;
        first_task = last_task = task;
        task->next = task->prev = NULL;
        return;
    }
    for (temp = first_task; temp != NULL; temp = temp->next) {
        if (task->priority < temp->priority) {
            task->prev = temp->prev;
            temp->prev = task;
            task->next = temp;
            if (task->prev == NULL)
                first_task = task;
            else
                task->prev->next = task;
            return;
        }
    }
    last_task->next = task;
    task->next = NULL;
    task->prev = last_task;
    last_task = task;
}

/* __DSPHandler's work for one task mail. */
static void handle(uint32_t mail) {
    DSPTaskInfo* task = curr_task;
    if (task == NULL) {
        if (!no_task_logged) {
            no_task_logged = 1;
            SL_ERROR(log_module, "the DSP sent 0x%08x with no task running", (unsigned)mail);
        }
        return;
    }
    if ((task->flags & DSP_TASK_FLAG_CANCEL) && mail == 0xDCD10002u)
        mail = 0xDCD10003u;
    switch (mail) {
    case 0xDCD10000u:
        task->state = DSP_TASK_STATE_RUN;
        if (task->init_cb != NULL)
            task->init_cb(task);
        break;
    case 0xDCD10001u:
        task->state = DSP_TASK_STATE_RUN;
        if (task->res_cb != NULL)
            task->res_cb(task);
        break;
    case 0xDCD10002u: {
        DSPTaskInfo* next = task->next != NULL ? task->next : first_task;
        if (next == task) {
            send(0xCDD10003u);
            if (task->res_cb != NULL)
                task->res_cb(task);
        } else {
            send(0xCDD10001u);
            run_task(next);
            task->state = DSP_TASK_STATE_YIELD;
            curr_task = next;
        }
        break;
    }
    case 0xDCD10003u:
        if (task->done_cb != NULL)
            task->done_cb(task);
        if (task->next == NULL && task == first_task) {
            send(0xCDD10002u);
            remove_task(task);
        } else {
            DSPTaskInfo* next = task->next != NULL ? task->next : first_task;
            send(0xCDD10001u);
            task->state = DSP_TASK_STATE_DONE;
            run_task(next);
            remove_task(task);
            curr_task = next;
        }
        break;
    case 0xDCD10004u:
        if (task->req_cb != NULL)
            task->req_cb(task);
        break;
    default: break;
    }
}

/* The DSP's interrupt: every task mail waiting, and those the handler's answers bring. */
static void dsp_interrupt(void* user) {
    (void)user;
    in_handler = 1;
    for (;;) {
        uint32_t mail;
        const int disabled = sl_os_irq_disable();
        if (task_mail_count == 0) {
            sl_os_irq_restore(disabled);
            break;
        }
        mail = task_mails[task_mail_head];
        task_mail_head = (task_mail_head + 1) % DSP_TASK_MAILS;
        task_mail_count--;
        sl_os_irq_restore(disabled);
        handle(mail);
        poll_microcode();
    }
    in_handler = 0;
}

/* Raises the DSP's interrupt for the task mails waiting. */
static void deliver(void) {
    if (task_mail_count == 0 || in_handler)
        return;
    if (!sl_os_is_started()) {
        dsp_interrupt(NULL);
        return;
    }
    if (interrupt.id == 0 || sl_os_irq_raise(interrupt) != SL_OK) {
        sl_os_irq_desc desc = {SL_SIZE(sl_os_irq_desc)};
        desc.fn = dsp_interrupt;
        desc.user = NULL;
        desc.name = "DSP";
        interrupt = sl_os_irq_create(&desc);
        if (sl_os_irq_raise(interrupt) != SL_OK) {
            dsp_interrupt(NULL);
            return;
        }
    }
    /* Deterministic mode delivers where the DSP answered, as normal mode does at that handoff, so a game spinning
       until a task's callback has run sees it run. */
    if (sl_os_is_deterministic() && !sl_os_is_irq_active() && sl_os_thread_current().id != 0)
        (void)sl_os_irq_dispatch();
}

/* Inside the handler, the handler's own loop delivers what the poll brings. */
static void pump(void) {
    poll_microcode();
    deliver();
}

void DSPInit(void) {
    if (initialized)
        return;
    first_task = last_task = curr_task = NULL;
    initialized = 1;
    if (sl_dsdk_dsp() == NULL && !no_microcode_logged) {
        no_microcode_logged = 1;
        SL_WARN(log_module, "DSPInit: no DSP microcode is registered, so the DSP takes no task");
    }
}

DSPTaskInfo* DSPAddTask(DSPTaskInfo* task) {
    int disabled;
    if (task == NULL)
        return NULL;
    disabled = sl_os_irq_disable();
    insert_task(task);
    task->state = DSP_TASK_STATE_INIT;
    task->flags = DSP_TASK_FLAG_ATTACHED;
    sl_os_irq_restore(disabled);
    if (task == first_task) {
        run_task(task);
        pump();
    }
    return task;
}

void DSPSendMailToDSP(uint32_t mail) {
    send(mail);
    pump();
}

uint32_t DSPCheckMailToDSP(void) { return 0; }

uint32_t DSPCheckMailFromDSP(void) {
    pump();
    return mailbox_full ? 1u : 0u;
}

uint32_t DSPReadMailFromDSP(void) {
    const int disabled = sl_os_irq_disable();
    const uint32_t mail = mailbox;
    mailbox_full = 0;
    sl_os_irq_restore(disabled);
    return mail;
}

void DSPAssertInt(void) { pump(); }

void __DSP_insert_task(DSPTaskInfo* task) {
    if (task != NULL)
        insert_task(task);
}

void __DSP_remove_task(DSPTaskInfo* task) {
    if (task != NULL)
        remove_task(task);
}

void __DSP_boot_task(DSPTaskInfo* task) {
    if (task != NULL) {
        curr_task = task;
        run_task(task);
        pump();
    }
}

void __DSP_exec_task(DSPTaskInfo* curr, DSPTaskInfo* next) {
    (void)curr;
    if (next != NULL) {
        curr_task = next;
        run_task(next);
        pump();
    }
}

void sl_dsdk_dsp_shutdown(void) {
    if (interrupt.id != 0 && sl_os_is_started())
        sl_os_irq_destroy(interrupt);
    interrupt.id = 0;
    initialized = 0;
    first_task = last_task = curr_task = NULL;
    mailbox = 0;
    mailbox_full = 0;
    task_mail_head = task_mail_count = 0;
    in_handler = 0;
    no_microcode_logged = 0;
    task_mails_lost_logged = 0;
    no_task_logged = 0;
}
