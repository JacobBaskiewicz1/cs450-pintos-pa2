#include "userprog/syscall.h"
#include <stdint.h>
#include <stdio.h>
#include <syscall-nr.h>
#include "stddef.h"
#include "threads/interrupt.h"
#include "threads/palloc.h"
#include "threads/thread.h"
#include "threads/vaddr.h"
#include "user/syscall.h"
#include "userprog/process.h"
#include "devices/shutdown.h"

#define USER
#define GETARG(off, t) ({\
  t val;\
  if(!get_user_buf((uint8_t*)&val, ((uint8_t*) f->esp)+off, sizeof(val)))\
    goto page_fault;\
  val;})

/* Reads a byte at user virtual address UADDR.
   UADDR must be below PHYS_BASE.
   Returns the byte value if successful, -1 if a segfault
   occurred. */
static int
get_user (const uint8_t *uaddr USER)
{
  int result;
  // if ((void*) uaddr >= PHYS_BASE) return -1;
  asm ("movl $1f, %0; movzbl %1, %0; 1:"
       : "=&a" (result) : "m" (*uaddr));
  return result;
}
 
/* Writes BYTE to user address UDST.
   UDST must be below PHYS_BASE.
   Returns true if successful, false if a segfault occurred. */
static bool
put_user (uint8_t *udst USER, uint8_t byte)
{
  int error_code;
  asm ("movl $1f, %0; movb %b2, %1; 1:"
       : "=&a" (error_code), "=m" (*udst) : "q" (byte));
  return error_code != -1;
}

static bool
get_user_buf (uint8_t *dest, const uint8_t *uaddr USER, size_t len)
{
  size_t i = 0;
  int b;
  if ((void*) uaddr > PHYS_BASE
      || len > (uintptr_t) PHYS_BASE - (uintptr_t) uaddr)
    return false;
  for (; i < len; i++) {
    b = get_user(uaddr+i);
    if (b == -1)
      return false;
    else
      dest[i] = (uint8_t) b;
  }
  return true;
}

static bool
get_user_str (char *dest, const char *uaddr USER, size_t len)
{
  size_t i = 0;
  int b;
  if ((void*) uaddr > PHYS_BASE)
    return false;
  if (len > (uintptr_t) PHYS_BASE - (uintptr_t) uaddr)
    len = (uintptr_t) PHYS_BASE - (uintptr_t) uaddr;
  for (; i < len; i++) {
    b = get_user((uint8_t*) uaddr+i);
    if (b == -1)
      return false;
    else
      dest[i] = (char) b;
    if (b == 0)
      return true;
  }
  return false;
}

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
  char* cmd_line_copy = palloc_get_page(0);
  pid_t pid = -1;
  if (cmd_line_copy != NULL
      && get_user_str(cmd_line_copy, cmd_line, PGSIZE))
    pid = process_execute(cmd_line_copy);
  if (cmd_line_copy != NULL)
    palloc_free_page(cmd_line_copy);
  return pid;
}

static int
syscall_wait (pid_t pid)
{
  return process_wait(pid);
}

static void
syscall_handler (struct intr_frame *f) 
{
  int num = GETARG(0, int);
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

  return;

page_fault:
  // printf ("Invalid address!\n");
  thread_exit ();
}
