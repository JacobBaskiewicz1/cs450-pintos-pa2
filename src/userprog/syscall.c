#include "userprog/syscall.h"
#include <stdint.h>
#include <stdio.h>
#include <syscall-nr.h>
#include "filesys/directory.h"
#include "filesys/file.h"
#include "filesys/filesys.h"
#include "list.h"
#include "stdbool.h"
#include "stddef.h"
#include "stdio.h"
#include "threads/interrupt.h"
#include "threads/palloc.h"
#include "threads/synch.h"
#include "threads/thread.h"
#include "threads/vaddr.h"
#include "user/syscall.h"
#include "userprog/process.h"
#include "devices/shutdown.h"
#include "devices/input.h"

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
put_user_buf (uint8_t *uaddr USER, const uint8_t *src, size_t len)
{
  size_t i = 0;
  if ((void*) uaddr > PHYS_BASE
      || len > (uintptr_t) PHYS_BASE - (uintptr_t) uaddr)
    return false;
  for (; i < len; i++) {
    if (!put_user(uaddr+i, src[i]))
      return false;
  }
  return true;
}

static bool
get_user_str (char *dest, const char *uaddr USER, size_t len)
{
  size_t i = 0;
  int b;
  dest[len-1] = 0;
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
  return true;
}

static void syscall_handler (struct intr_frame *);

static struct file*
get_file_from_fd(int fd)
{
  struct thread* cur = thread_current();
  struct list_elem* e;
  for (e = list_begin (&cur->files); e != list_end (&cur->files);
        e = list_next (e))
  {
    struct file* file = list_entry(e, struct file, elem);
    if (file->fd == fd)
      return file;
  }
  return NULL;
}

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
  char buf[64];
  unsigned written = 0;
  struct file *file;
  if (fd != STDOUT_FILENO) {
    file = get_file_from_fd(fd);
    if (file == NULL)
      thread_exit();
  }
  while (size > 64) {
    if (!get_user_buf((uint8_t*) buf, buffer, 64))
      thread_exit();

    if (fd == STDOUT_FILENO) {
      putbuf(buf, 64);
      written += 64;
    } else {
      lock_acquire(&fs_lock);
      int chunk_written = file_write(file, buf, 64);
      lock_release(&fs_lock);
      written += chunk_written;
      if (chunk_written != 64)
        return written;
    }

    size -= 64;
    buffer += 64;
  }

  if (!get_user_buf((uint8_t*) buf, buffer, size))
    thread_exit();

  if (fd == STDOUT_FILENO) {
    putbuf(buf, size);
    written += size;
  } else {
    lock_acquire(&fs_lock);
    unsigned chunk_written = file_write(file, buf, size);
    lock_release(&fs_lock);
    written += chunk_written;
  }
  return written;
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
      && get_user_str(cmd_line_copy, cmd_line, PGSIZE)) {
    cmd_line_copy[PGSIZE-1] = '\0';
    pid = process_execute(cmd_line_copy);
  }
  if (cmd_line_copy != NULL)
    palloc_free_page(cmd_line_copy);
  return pid;
}

static int
syscall_wait (pid_t pid)
{
  return process_wait(pid);
}

static int
syscall_open (const char* filename_user USER)
{
  struct thread* cur = thread_current();
  char filename[NAME_MAX+1];
  struct file* fileCur;
  if (!get_user_str(filename, filename_user, sizeof(filename))) {
    thread_exit();
    NOT_REACHED()
  }
  if (filename[NAME_MAX] != '\0')
    return -1;
  lock_acquire(&fs_lock);
  fileCur = filesys_open(filename);
  lock_release(&fs_lock);
  if (fileCur == NULL) {
    return -1;
  }
  fileCur->fd = cur->next_fd++;
  list_push_back(&cur->files, &fileCur->elem);
  return fileCur->fd;
}

static bool
syscall_create(const char* filename_user USER, unsigned initial_size)
{
  char filename[NAME_MAX+1];
  bool result;
  if (!get_user_str(filename, filename_user, sizeof(filename)))
    thread_exit();
  if (filename[NAME_MAX] != '\0')
    return false;
  lock_acquire(&fs_lock);
  result = filesys_create(filename, initial_size);
  lock_release(&fs_lock);
  return result;
}

static bool
syscall_remove(const char *filename_user USER)
{
  char filename[NAME_MAX+1];
  bool result;
  if (!get_user_str(filename, filename_user, sizeof(filename)))
    thread_exit();
  if (filename[NAME_MAX] != '\0')
    return false;
  lock_acquire(&fs_lock);
  result = filesys_remove(filename);
  lock_release(&fs_lock);
  return result;
}

static int
syscall_filesize(int fd)
{
  struct file* file = get_file_from_fd(fd);
  int result;
  if (file == NULL)
    thread_exit();
  lock_acquire(&fs_lock);
  result = file_length(file);
  lock_release(&fs_lock);
  return result;
}

static void
syscall_close(int fd)
{
  struct file* file = get_file_from_fd(fd);
  if (file == NULL)
    thread_exit();
  list_remove(&file->elem);
  lock_acquire(&fs_lock);
  file_close(file);
  lock_release(&fs_lock);
}

static int
syscall_read(int fd, void *buffer USER, unsigned size)
{
  char buf[64];
  unsigned read = 0;
  struct file *file;
  if (fd != STDIN_FILENO) {
    file = get_file_from_fd(fd);
    if (file == NULL)
      thread_exit();
  } else {
    buf[0] = input_getc();
    put_user_buf(buffer, (uint8_t*) buf, 1);
    return 1;
  }
  while (size > 64) {
    lock_acquire(&fs_lock);
    int chunk_read = file_read(file, buf, 64);
    lock_release(&fs_lock);
    read += chunk_read;

    if (!put_user_buf(buffer, (uint8_t*) buf, chunk_read))
      thread_exit();

    if (chunk_read != 64)
      return read;

    size -= 64;
    buffer += 64;
  }

  lock_acquire(&fs_lock);
  unsigned chunk_read = file_read(file, buf, size);
  lock_release(&fs_lock);
  read += chunk_read;

  if (!put_user_buf(buffer, (uint8_t*) buf, chunk_read))
    thread_exit();

  return read;
}

static void
syscall_seek(int fd, unsigned pos)
{
  struct file* file = get_file_from_fd(fd);
  if (file == NULL)
    thread_exit();
  lock_acquire(&fs_lock);
  file_seek(file, pos);
  lock_release(&fs_lock);
}

static unsigned
syscall_tell(int fd)
{
  struct file* file = get_file_from_fd(fd);
  unsigned result;
  if (file == NULL)
    thread_exit();
  lock_acquire(&fs_lock);
  result = file_tell(file);
  lock_release(&fs_lock);
  return result;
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
  case SYS_OPEN:
    f->eax = syscall_open(GETARG(4, const char*));
    break;
  case SYS_FILESIZE:
    f->eax = syscall_filesize(GETARG(4, int));
    break;
  case SYS_CREATE:               // fd                   // size
    f->eax = syscall_create(GETARG(4, const char*), GETARG(8, unsigned int));
    break;
  case SYS_CLOSE:
    syscall_close(GETARG(4, int));
    break;
  case SYS_SEEK:
    syscall_seek(GETARG(4, int), GETARG(8, unsigned));
    break;
  case SYS_TELL:
    f->eax = syscall_tell(GETARG(4, int));
    break;
  case SYS_REMOVE:
    f->eax = syscall_remove(GETARG(4, const char*));
    break;
  case SYS_READ:
    f->eax = syscall_read(GETARG(4, int), 
                          GETARG(8, void *), 
                          GETARG(12, unsigned int));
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
