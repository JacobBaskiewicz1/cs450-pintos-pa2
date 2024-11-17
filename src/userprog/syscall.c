#include "userprog/syscall.h"
#include <stdio.h>
#include <syscall-nr.h>
#include "threads/interrupt.h"
#include "threads/thread.h"
#include "user/syscall.h"
#include "userprog/process.h"
#include "devices/shutdown.h"

#define USER
#define GETARG(off, t) *(t*)(((char*) f->esp)+off)

static void syscall_handler (struct intr_frame *);

void
syscall_init (void) 
{
  intr_register_int (0x30, 3, INTR_ON, syscall_handler, "syscall");
}

static void
syscall_halt (void)
{
  shutdown_power_off ();
}

static int
syscall_write(int fd, const void *buffer USER, unsigned size)
{
  if (fd != STDOUT_FILENO)
    return -1;
  
  putbuf(buffer, size);
  return 0;
}

static void
syscall_exit (int status)
{
  struct thread* cur = thread_current();
  cur->exit_status = status;
  thread_exit ();
}

static pid_t
syscall_exec (const char *cmd_line USER)
{
  return process_execute(cmd_line);
}

static int
syscall_wait (pid_t pid)
{
  return process_wait(pid);
}

static void
syscall_handler (struct intr_frame *f) 
{
  int num = *(int*)f->esp;
  switch (num) {
  case SYS_HALT:
    syscall_halt();
    break;
  case SYS_WRITE:
    // esp+4 : fd
    // esp+8 : buffer
    // esp+12 : size
    f->eax = syscall_write(GETARG(4, int), 
                           GETARG(8, const void *), 
                           GETARG(12, unsigned int));
    break;
  case SYS_EXIT:
    syscall_exit(GETARG(4, int));
    break;
  case SYS_EXEC:
    f->eax = syscall_exec(GETARG(4, const char*));
    break;
  case SYS_WAIT:
    f->eax = syscall_wait(GETARG(4, int));
    break;
  default:
    printf ("unhandled system call!\n");
    thread_exit ();
  }
}
