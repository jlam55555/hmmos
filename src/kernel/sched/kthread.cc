#include "sched/kthread.h"
#include "asm.h"
#include "memdefs.h"
#include "mm/kmalloc.h"
#include "mm/virt.h"
#include "nonstd/libc.h"
#include "nonstd/node_hash_map.h"
#include "page_table.h"
#include "perf.h"
#include "proc/process.h"
#include "sched/lock.h"
#include "stack.h"
#include "timer.h"
#include "util/algorithm.h"
#include "util/assert.h"
#include <cstddef>
#include <limits>

namespace sched {

KernelThread::KernelThread(Scheduler &_scheduler, void *_stack)
    : stack{_stack}, scheduler(_scheduler) {}

Scheduler::Scheduler() {
  // Insert a dummy TID at \a InvalidTID, so no process ever uses it.
  tid_map.emplace(InvalidTID, nullptr);
}

ThreadID Scheduler::bootstrap() {
  // Can't call `bootstrap()` on an already-running scheduler.
  ASSERT(running == nullptr);
  running = new KernelThread(*this);
  ASSERT(running != nullptr);
  assign_next_tid(running);

  // \note The kernel should create a dummy runnable task (idle task)
  // so that something is always schedulable. `schedule()` will crash
  // and burn if there doesn't exist any schedulable tasks.

  return running->tid;
}

ThreadID Scheduler::new_thread(proc::Process *proc, void (*fcn)(void *),
                               void *data) {
  // Allocate a new stack, and set it up so that it looks like we've
  // just called into `switch_task()` with the return address being
  // the beginning of `f()`.

  // Note: the kernel heap implementation ensures that this is
  // page-aligned.
  void *stk = ::operator new(PG_SZ);
  ASSERT(stk != nullptr);

  // Go to the top of the stack.
  stk = (char *)stk + PG_SZ;

  auto *thread = new KernelThread(*this);
  ASSERT(thread != nullptr);
  assign_next_tid(thread);
  thread->stack = arch::sched::setup_stack(stk, thread, fcn, data);
  thread->proc = proc;

  // Add thread to the end of the round-robin space.
  runnable.push_back(*thread);

  return thread->tid;
}

void Scheduler::recycle_thread(ThreadID tid, proc::Process *new_proc,
                               void (*fcn)(void *), void *data) {
  auto it = tid_map.find(tid);
  ASSERT(it != tid_map.end() && it->second != nullptr);
  KernelThread *thread = it->second;
  ASSERT(thread->proc != nullptr);

  auto *stack_bot =
      (char *)util::algorithm::floor_pow2<PG_SZ>((size_t)thread->stack);
  auto *stack_top = stack_bot + PG_SZ;
  // #if 0
  //   // NOCOMMIT
  //   // This nukes the stack btw.
  //   nonstd::memset(stack_bot, 0, PG_SZ);
  // #endif
  // #if 0
  //   // I don't think we need to set this if we're immediately scheduling the
  //   current thread. thread->stack = arch::sched::setup_stack(stack_top,
  //   thread, fcn, data);
  // #endif
  auto *old_proc = thread->proc;
  nonstd::printf("NOCOMMIT old_proc=%xu new_proc=%xu pd=%xu\r\n",
                 (uintptr_t)old_proc, (uintptr_t)new_proc,
                 (uintptr_t)arch::page_table::get_page_directory());

  // We have to atomically destruct the old process and point the
  // scheduler at the new process, otherwise the scheduler may
  // schedule to an invalid process. The exact order of the process
  // dtor nand setting thread->proc doesn't matter.
  mutex_lock();
  thread->proc = new_proc;
  delete old_proc;
  mutex_unlock();

  new_proc->enter_virtual_address_space();
  // NOCOMMIT
  // arch::page_table::set_page_directory(new_proc->page_directory);

  // This can only happen when exec() is called from the current
  // thread.
  ASSERT(running == thread);

  nonstd::printf("NOCOMMIT got here 12345 pd=%xu\r\n",
                 (uintptr_t)arch::page_table::get_page_directory());

  (*fcn)(data);
}

const KernelThread *Scheduler::choose_task() const {
  ASSERT(running);

  // Round-robin from the runnable list.
  if (!runnable.empty()) {
    return &*runnable.begin();
  }

  // Runnable list is empty, check if the current task is runnable.
  if (running->runnable) {
    return running;
  }

  // Nothing to schedule.
  return nullptr;
}

void Scheduler::schedule(bool switch_stack) {
  mutex_lock();

  ASSERT(running);

  KernelThread *new_task = const_cast<KernelThread *>(choose_task());
  KernelThread *current_task = running;

  nonstd::printf("NOCOMMIT current_task=0x%x new_task=0x%x\r\n",
                 (size_t)running, (size_t)new_task);

  // We should always be able to find a new task since there is a
  // dummy (always-schedulable) task.
  ASSERT(new_task);

  if (new_task == current_task) {
    // Nothing to do here.
    mutex_unlock();
    return;
  }

  // Do all the bookkeeping here, before we switch stacks. We can't do
  // this after switching stacks or else we'll be updating the
  // bookkeeping from the `new_task's` last context switch.
  running = new_task;
  new_task->erase();
  runnable.push_back(*current_task);
  context_switch_start = arch::time::rdtsc();

  if (new_task->proc != nullptr) {
    // Switch to userspace proc thread.
    new_task->proc->enter_virtual_address_space();
  } else if (current_task->proc != nullptr) {
    // Switch from userspace proc thread to kernel thread.
    arch::page_table::set_page_directory(mem::virt::get_canonical_pt());
  }

  // Unit tests aren't multithreaded, don't actually switch stacks but
  // do the rest of the bookkeeping.
  if (likely(switch_stack)) {
    arch::sched::switch_stack(&current_task->stack, new_task->stack);
  }

  // We've swapped stacks now.
  post_context_switch_bookkeeping();
}

void Scheduler::print_stats() const {
  // Note: runnable.size() is slow.
  nonstd::printf("scheduler stats:\r\n"
                 "\tcontext switches: %u\r\n"
                 "\tcycles/switch: %llu\r\n"
                 "\trunnable count: %u\r\n",
                 context_switch_count,
                 context_switch_cum_cycles / context_switch_count,
                 runnable.size());
}

void Scheduler::post_context_switch_bookkeeping() {
  context_switch_cum_cycles += arch::time::rdtsc() - context_switch_start;
  ++context_switch_count;

  if (unlikely(pending_deletion)) {
    delete_task(pending_deletion);
    pending_deletion = nullptr;
  }

  if (unlikely(context_switch_count % 100 == 0)) {
    print_stats();
  }

  // TODO: do we need to irqrestore here?
  mutex_unlock();
}

void Scheduler::destroy_thread(KernelThread *thread, bool switch_stack) {
  if (thread == nullptr) {
    thread = running;
  }

  ASSERT(thread);
  ASSERT(&thread->scheduler == this);

  bool destroy_current = thread == running;
  if (!destroy_current) {
    // If we're not cleaning up the current thread, the process is
    // relatively straightforward, and we can delete it right away.
    // We also don't have to schedule away right away.
    delete_task(thread);
  } else {
    // We can't safely deallocate the kernel thread and its
    // resources before scheduling away, so let's mark it for
    // deletion and clean it after the next call to `schedule()`.
    thread->runnable = false;

    // We should never have two threads pending deletion
    // simultaneously.
    ASSERT(pending_deletion == nullptr);
    pending_deletion = thread;

    schedule(switch_stack);
  }
}

void Scheduler::delete_task(KernelThread *thread) {
  ASSERT(thread);
  ASSERT(&thread->scheduler == this);

  thread->erase();
  tid_map.erase(thread->tid);

  // TODO: use std::byte* in more places rather than void*
  auto *stack_pg =
      (std::byte *)util::algorithm::floor_pow2<PG_SZ>((size_t)thread->stack);
  delete stack_pg;
  delete thread;
}

void Scheduler::assign_next_tid(KernelThread *new_thread) {
  // No available IDs. Note that the \ref InvalidTID ThreadID is
  // already consumed by a dummy entry, so the loop below will skip
  // this ID.
  ASSERT(tid_map.size() != std::numeric_limits<ThreadID>::max());

  while (!tid_map.try_emplace(tid_counter++, new_thread).second) {
  }
  new_thread->tid = tid_counter - 1;
}

extern "C" {
void on_thread_start(KernelThread *thread, void (*fcn)(void *), void *data) {
  ASSERT(thread);
  thread->scheduler.post_context_switch_bookkeeping();
}
}

} // namespace sched
