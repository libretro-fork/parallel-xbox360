#ifndef _GNU_SOURCE
#define _GNU_SOURCE /* the names of x86-64's registers in a signal's context */
#endif
#include "core_host_fault.h"

#include <stddef.h>
#include <string.h>

#include "core_load_store.h"

#if defined(__x86_64__) || defined(_M_X64)
#define XE_FAULT_X64 1
#include <xmmintrin.h>
#elif defined(_M_ARM64)
#include <intrin.h>
#endif

#define HANDLERS 8

/* From the first on, and a null one after the last. */
static struct {
  xe_fault_handler handler;
  void *data;
} handlers[HANDLERS + 1];

/* Rounds to the nearest, keeps what is next to zero, and raises nothing. The
 * thread may have the guest's way, which it gets back with its registers. */
static void host_floats(void) {
#ifdef XE_FAULT_X64
  _mm_setcsr(0x1F80);
#elif defined(_M_ARM64)
  _WriteStatusReg(ARM64_SYSREG(3, 3, 4, 4, 0), 0);
#elif defined(__aarch64__)
  __asm__ __volatile__("msr fpcr, %0" : : "r"((uint64_t)0) : "memory");
#endif
}

static int offered(xe_host_fault *fault) {
  size_t i;
  for (i = 0; handlers[i].handler; ++i)
    if (handlers[i].handler(fault, handlers[i].data)) return 1;
  return 0;
}

static int install_first(void);
static void uninstall_last(void);

int xe_fault_install(xe_fault_handler handler, void *data) {
  size_t i = 0;
  while (i < HANDLERS && handlers[i].handler) ++i;
  if (i == HANDLERS || (!i && !install_first())) return 0;
  handlers[i].data = data;
  handlers[i].handler = handler;
  return 1;
}

void xe_fault_uninstall(xe_fault_handler handler, void *data) {
  size_t i = 0;
  while (i < HANDLERS &&
      (handlers[i].handler != handler || handlers[i].data != data)) ++i;
  if (i == HANDLERS) return;
  for (; i < HANDLERS; ++i) handlers[i] = handlers[i + 1];
  if (!handlers[0].handler) uninstall_last();
}

void xe_fault_divert(xe_host_fault *fault, void (*thunk)(void)) {
#ifdef XE_FAULT_X64
  /* A call leaves the stack eight bytes off a multiple of 16, and code counts
   * on that. The null return address ends a walk of the stack. */
  const uint64_t stack =
      (xe_fault_register(fault, XE_FAULT_STACK_POINTER) & ~(uint64_t)15) - 8;
  *(uint64_t *)(uintptr_t)stack = 0;
  xe_fault_set_register(fault, XE_FAULT_STACK_POINTER, stack);
#endif
  xe_fault_set_pc(fault, (uint64_t)(uintptr_t)thunk);
}

#ifdef _WIN32
#include <windows.h>

static void *installed;

static LONG CALLBACK on_exception(PEXCEPTION_POINTERS info) {
  const EXCEPTION_RECORD *const record = info->ExceptionRecord;
  xe_host_fault fault;
  memset(&fault, 0, sizeof(fault));
  switch (record->ExceptionCode) {
    case EXCEPTION_BREAKPOINT:
    case EXCEPTION_ILLEGAL_INSTRUCTION:
      fault.kind = XE_FAULT_INSTRUCTION;
      break;
    case EXCEPTION_ACCESS_VIOLATION:
      fault.kind = XE_FAULT_ACCESS;
      fault.access = record->ExceptionInformation[0] == 0 ? XE_FAULT_READS :
          record->ExceptionInformation[0] == 1 ? XE_FAULT_WRITES :
          XE_FAULT_OTHER;
      fault.address = record->ExceptionInformation[1];
      break;
    default:
      return EXCEPTION_CONTINUE_SEARCH;
  }
  fault.context = info->ContextRecord;
  host_floats();
  return offered(&fault) ? EXCEPTION_CONTINUE_EXECUTION :
      EXCEPTION_CONTINUE_SEARCH;
}

static int install_first(void) {
  installed = AddVectoredExceptionHandler(1, on_exception);
  return installed != NULL;
}

static void uninstall_last(void) {
  RemoveVectoredExceptionHandler(installed);
  installed = NULL;
}

#define CONTEXT_OF(fault) ((CONTEXT *)(fault)->context)

#ifdef XE_FAULT_X64
uint64_t xe_fault_pc(const xe_host_fault *fault) {
  return CONTEXT_OF(fault)->Rip;
}
void xe_fault_set_pc(xe_host_fault *fault, uint64_t pc) {
  CONTEXT_OF(fault)->Rip = pc;
}
/* From Rax to R15 they are in the order of instructions. */
uint64_t xe_fault_register(const xe_host_fault *fault, unsigned index) {
  return (&CONTEXT_OF(fault)->Rax)[index];
}
void xe_fault_set_register(xe_host_fault *fault, unsigned index,
    uint64_t value) {
  (&CONTEXT_OF(fault)->Rax)[index] = value;
}
#else
uint64_t xe_fault_pc(const xe_host_fault *fault) {
  return CONTEXT_OF(fault)->Pc;
}
void xe_fault_set_pc(xe_host_fault *fault, uint64_t pc) {
  CONTEXT_OF(fault)->Pc = pc;
}
uint64_t xe_fault_register(const xe_host_fault *fault, unsigned index) {
  return index == 31 ? CONTEXT_OF(fault)->Sp : CONTEXT_OF(fault)->X[index];
}
void xe_fault_set_register(xe_host_fault *fault, unsigned index,
    uint64_t value) {
  if (index == 31) CONTEXT_OF(fault)->Sp = value;
  else CONTEXT_OF(fault)->X[index] = value;
}
uint64_t xe_fault_vector(const xe_host_fault *fault, unsigned index) {
  return CONTEXT_OF(fault)->V[index].Low;
}
void xe_fault_set_vector(xe_host_fault *fault, unsigned index,
    uint64_t value) {
  CONTEXT_OF(fault)->V[index].Low = value;
  CONTEXT_OF(fault)->V[index].High = 0;
}
#endif

#else

#include <signal.h>
#ifdef __APPLE__
#include <sys/ucontext.h>
#else
#include <ucontext.h>
#endif

static const int signals[] = {SIGILL, SIGSEGV, SIGBUS, SIGTRAP};
#define SIGNALS (sizeof(signals) / sizeof(*signals))
/* What was there before. */
static struct sigaction earlier[SIGNALS];

/* As if there were no handler here. The one here stays, for there are more
 * faults that are for others and then some that are not. */
static void pass_on(int number, siginfo_t *info, void *context) {
  size_t i = 0;
  while (i < SIGNALS - 1 && signals[i] != number) ++i;
  if (earlier[i].sa_flags & SA_SIGINFO) {
    earlier[i].sa_sigaction(number, info, context);
  } else if (earlier[i].sa_handler == SIG_IGN && info->si_code <= 0) {
    return;
  } else if (earlier[i].sa_handler != SIG_DFL &&
      earlier[i].sa_handler != SIG_IGN) {
    earlier[i].sa_handler(number);
  } else {
    /* The system ends the process, as it would have. A fault happens again, but
     * what is past its instruction, or was sent, does not. */
    struct sigaction usual;
    memset(&usual, 0, sizeof(usual));
    usual.sa_handler = SIG_DFL;
    sigaction(number, &usual, NULL);
    if (number == SIGTRAP || info->si_code <= 0) raise(number);
  }
}

#ifdef __APPLE__

/* The context can be off the bounds it should be on, so that no more than the
 * pointer in it is read. */
static mcontext_t machine_context(void *context) {
  mcontext_t machine;
  memcpy(&machine, (char *)context + offsetof(ucontext_t, uc_mcontext),
      sizeof(machine));
  return machine;
}
#define CONTEXT_OF(fault) ((mcontext_t)(fault)->context)

#ifdef XE_FAULT_X64
static void look(xe_host_fault *fault, void *context) {
  const mcontext_t machine = machine_context(context);
  fault->context = machine;
  fault->access = machine->__es.__err & 2 ? XE_FAULT_WRITES : XE_FAULT_READS;
}
uint64_t xe_fault_pc(const xe_host_fault *fault) {
  return CONTEXT_OF(fault)->__ss.__rip;
}
void xe_fault_set_pc(xe_host_fault *fault, uint64_t pc) {
  CONTEXT_OF(fault)->__ss.__rip = pc;
}
/* rax, rbx, rcx, rdx, rdi, rsi, rbp, rsp and r8 on. */
static const unsigned char order[8] = {0, 2, 3, 1, 7, 6, 5, 4};
uint64_t xe_fault_register(const xe_host_fault *fault, unsigned index) {
  uint64_t value;
  memcpy(&value, (const char *)&CONTEXT_OF(fault)->__ss +
      (index < 8 ? order[index] : index) * 8, 8);
  return value;
}
void xe_fault_set_register(xe_host_fault *fault, unsigned index,
    uint64_t value) {
  memcpy((char *)&CONTEXT_OF(fault)->__ss +
      (index < 8 ? order[index] : index) * 8, &value, 8);
}
#else
static void look(xe_host_fault *fault, void *context) {
  const mcontext_t machine = machine_context(context);
  fault->context = machine;
  fault->access = XE_FAULT_OTHER;
  /* A jump to where nothing is faults before there is an instruction. */
  if (fault->kind == XE_FAULT_ACCESS && machine->__ss.__pc != fault->address) {
    const int writes =
        xe_arm64_writes(*(const uint32_t *)(uintptr_t)machine->__ss.__pc);
    if (writes >= 0) fault->access = writes ? XE_FAULT_WRITES : XE_FAULT_READS;
  }
}
uint64_t xe_fault_pc(const xe_host_fault *fault) {
  return CONTEXT_OF(fault)->__ss.__pc;
}
void xe_fault_set_pc(xe_host_fault *fault, uint64_t pc) {
  CONTEXT_OF(fault)->__ss.__pc = pc;
}
/* x0 to x28, the frame pointer, the link register and the stack pointer. */
uint64_t xe_fault_register(const xe_host_fault *fault, unsigned index) {
  uint64_t value;
  memcpy(&value, (const char *)&CONTEXT_OF(fault)->__ss + index * 8, 8);
  return value;
}
void xe_fault_set_register(xe_host_fault *fault, unsigned index,
    uint64_t value) {
  memcpy((char *)&CONTEXT_OF(fault)->__ss + index * 8, &value, 8);
}
uint64_t xe_fault_vector(const xe_host_fault *fault, unsigned index) {
  uint64_t value;
  memcpy(&value, &CONTEXT_OF(fault)->__ns.__v[index], 8);
  return value;
}
void xe_fault_set_vector(xe_host_fault *fault, unsigned index,
    uint64_t value) {
  memset(&CONTEXT_OF(fault)->__ns.__v[index], 0, 16);
  memcpy(&CONTEXT_OF(fault)->__ns.__v[index], &value, 8);
}
#endif

#else

#define CONTEXT_OF(fault) ((mcontext_t *)(fault)->context)

#ifdef XE_FAULT_X64
static void look(xe_host_fault *fault, void *context) {
  mcontext_t *const machine = &((ucontext_t *)context)->uc_mcontext;
  fault->context = machine;
  fault->access =
      machine->gregs[REG_ERR] & 2 ? XE_FAULT_WRITES : XE_FAULT_READS;
}
uint64_t xe_fault_pc(const xe_host_fault *fault) {
  return (uint64_t)CONTEXT_OF(fault)->gregs[REG_RIP];
}
void xe_fault_set_pc(xe_host_fault *fault, uint64_t pc) {
  CONTEXT_OF(fault)->gregs[REG_RIP] = (greg_t)pc;
}
static const unsigned char order[16] = {REG_RAX, REG_RCX, REG_RDX, REG_RBX,
    REG_RSP, REG_RBP, REG_RSI, REG_RDI, REG_R8, REG_R9, REG_R10, REG_R11,
    REG_R12, REG_R13, REG_R14, REG_R15};
uint64_t xe_fault_register(const xe_host_fault *fault, unsigned index) {
  return (uint64_t)CONTEXT_OF(fault)->gregs[order[index]];
}
void xe_fault_set_register(xe_host_fault *fault, unsigned index,
    uint64_t value) {
  CONTEXT_OF(fault)->gregs[order[index]] = (greg_t)value;
}
#else
#include <asm/sigcontext.h>

/* The part of the context with that number, or null. */
static struct _aarch64_ctx *part_of(mcontext_t *machine, uint32_t magic) {
  char *at = (char *)machine->__reserved;
  for (;;) {
    struct _aarch64_ctx *const part = (struct _aarch64_ctx *)(void *)at;
    if (part->magic == magic) return part;
    if (!part->magic || !part->size) return NULL;
    at += part->size;
  }
}
static void look(xe_host_fault *fault, void *context) {
  mcontext_t *const machine = &((ucontext_t *)context)->uc_mcontext;
  const struct esr_context *reason;
  int writes = -1;
  fault->context = machine;
  fault->more = part_of(machine, FPSIMD_MAGIC);
  fault->access = XE_FAULT_OTHER;
  if (fault->kind != XE_FAULT_ACCESS) return;
  reason = (const struct esr_context *)(void *)part_of(machine, ESR_MAGIC);
  /* An access of data, of which bit 6 is a write. */
  if (reason && (reason->esr >> 26 & 0x3E) == 0x24)
    writes = (int)(reason->esr >> 6 & 1);
  /* A jump to where nothing is faults before there is an instruction. */
  else if (machine->pc != fault->address)
    writes = xe_arm64_writes(*(const uint32_t *)(uintptr_t)machine->pc);
  if (writes >= 0) fault->access = writes ? XE_FAULT_WRITES : XE_FAULT_READS;
}
uint64_t xe_fault_pc(const xe_host_fault *fault) {
  return CONTEXT_OF(fault)->pc;
}
void xe_fault_set_pc(xe_host_fault *fault, uint64_t pc) {
  CONTEXT_OF(fault)->pc = pc;
}
uint64_t xe_fault_register(const xe_host_fault *fault, unsigned index) {
  return index == 31 ? CONTEXT_OF(fault)->sp : CONTEXT_OF(fault)->regs[index];
}
void xe_fault_set_register(xe_host_fault *fault, unsigned index,
    uint64_t value) {
  if (index == 31) CONTEXT_OF(fault)->sp = value;
  else CONTEXT_OF(fault)->regs[index] = value;
}
uint64_t xe_fault_vector(const xe_host_fault *fault, unsigned index) {
  const struct fpsimd_context *const vectors =
      (const struct fpsimd_context *)fault->more;
  uint64_t value = 0;
  if (vectors) memcpy(&value, &vectors->vregs[index], 8);
  return value;
}
void xe_fault_set_vector(xe_host_fault *fault, unsigned index,
    uint64_t value) {
  struct fpsimd_context *const vectors = (struct fpsimd_context *)fault->more;
  if (!vectors) return;
  memset(&vectors->vregs[index], 0, 16);
  memcpy(&vectors->vregs[index], &value, 8);
}
#endif
#endif

static void on_signal(int number, siginfo_t *info, void *context) {
  /* One that was sent is no fault, and it says nothing of what is here. */
  if (info->si_code > 0) {
    xe_host_fault fault;
    memset(&fault, 0, sizeof(fault));
    fault.kind = number == SIGSEGV || number == SIGBUS ? XE_FAULT_ACCESS :
        XE_FAULT_INSTRUCTION;
    fault.address = (uint64_t)(uintptr_t)info->si_addr;
    host_floats();
    look(&fault, context);
    if (offered(&fault)) return;
  }
  pass_on(number, info, context);
}

static int install_first(void) {
  struct sigaction action;
  size_t i;
  memset(&action, 0, sizeof(action));
  action.sa_sigaction = on_signal;
  sigemptyset(&action.sa_mask);
  /* On the thread's other stack, for its own may be what is at its end. And
   * with the signal let through: a handler faults on guest memory it protects
   * itself, which the system would end the process for, or try for ever. */
  action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
  for (i = 0; i < SIGNALS; ++i) {
    if (sigaction(signals[i], &action, &earlier[i])) {
      while (i--) sigaction(signals[i], &earlier[i], NULL);
      return 0;
    }
  }
  return 1;
}

static void uninstall_last(void) {
  size_t i;
  for (i = 0; i < SIGNALS; ++i) sigaction(signals[i], &earlier[i], NULL);
}

#endif
