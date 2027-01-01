/* What is asked of the threads that processors have. A thread belongs to one
 * processor at a time, its home, and only that one changes what there is to
 * the thread: the list it is in and why. Everybody else leaves word, a few
 * bits, and the home finds them when it looks into its box. A thread's mail is
 * in one box at most however much is asked, so sending takes no memory. One
 * that arrives where its thread no longer is goes on to where it is. */
#ifndef XE_CORE_THREAD_MAIL_H
#define XE_CORE_THREAD_MAIL_H

#include <queues/mpsc_stack.h>
#include <retro_atomic.h>
#include <retro_inline.h>

enum { XE_MAIL_NO_HOME = -1, XE_MAIL_NEVER = -2 };

typedef struct xe_thread_mail {
  mpsc_stack_node_t link; /* first */
  void *item;             /* the thread */
  retro_atomic_int_t wanted;
  retro_atomic_int_t home;
} xe_thread_mail;

typedef mpsc_stack_t xe_mailbox;

static INLINE void xe_thread_mail_init(xe_thread_mail *mail, void *item) {
  mail->link.next = NULL;
  mail->item = item;
  retro_atomic_int_init(&mail->wanted, 0);
  retro_atomic_int_init(&mail->home, XE_MAIL_NO_HOME);
}

static INLINE int xe_thread_mail_home(xe_thread_mail *mail) {
  return retro_atomic_load_acquire_int(&mail->home);
}

/* Its first home, or that it never gets one. 0 if that was settled before. */
static INLINE int xe_thread_mail_settle(xe_thread_mail *mail, int home) {
  return retro_atomic_cas_int(&mail->home, XE_MAIL_NO_HOME, home);
}

/* Nonzero if the caller has to send it, and nobody else does: whoever sent it
 * before has not been answered, and the answer is for all that is asked. */
static INLINE int xe_thread_mail_ask(xe_thread_mail *mail, int wanted) {
  return retro_atomic_fetch_or_int(&mail->wanted, wanted) == 0;
}

/* To the home it has, which is returned, for whoever wakes it. The thread's
 * memory has to last until the mail is opened, wherever that is. */
static INLINE int xe_thread_mail_send(xe_thread_mail *mail,
    xe_mailbox *boxes) {
  const int home = xe_thread_mail_home(mail);
  mpsc_stack_push(&boxes[home], &mail->link);
  return home;
}

/* From its home only, which gives it away with this and looks at nothing of
 * the thread's after. As xe_thread_mail_ask: send it if this is nonzero. */
static INLINE int xe_thread_mail_move(xe_thread_mail *mail, int home,
    int wanted) {
  /* In this order: mail that is found at the new home says that it came. */
  const int send = xe_thread_mail_ask(mail, wanted);
  retro_atomic_store_release_int(&mail->home, home);
  return send;
}

/* All there is in the box, the oldest first. Of its processor only. */
static INLINE xe_thread_mail *xe_mailbox_take(xe_mailbox *box) {
  return (xe_thread_mail *)mpsc_stack_reverse(mpsc_stack_drain(box));
}

/* Before xe_thread_mail_open, which lets others send it again. */
static INLINE xe_thread_mail *xe_thread_mail_next(const xe_thread_mail *mail) {
  return (xe_thread_mail *)mail->link.next;
}

/* What was asked, for the home to do all of it. */
static INLINE int xe_thread_mail_open(xe_thread_mail *mail) {
  return retro_atomic_exchange_int(&mail->wanted, 0);
}

#endif
