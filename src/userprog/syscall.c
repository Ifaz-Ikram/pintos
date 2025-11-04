#include "userprog/syscall.h"
#include <stdio.h>
#include <syscall-nr.h>
#include "threads/interrupt.h"
#include "threads/thread.h"
#include "threads/vaddr.h"
#include "threads/palloc.h"
#include "userprog/process.h"
#include "userprog/pagedir.h"
#include "filesys/filesys.h"
#include "filesys/file.h"
#include "devices/input.h"
#include "devices/shutdown.h"

static void syscall_handler (struct intr_frame *);
static bool is_valid_ptr (const void *ptr);
static bool is_valid_string (const char *str);
static int get_user (const uint8_t *uaddr);
static bool put_user (uint8_t *udst, uint8_t byte);
static int get_user_int (const int *uaddr);
static void exit_with_error (void);

/* Terminate process with exit code -1 */
static void
exit_with_error (void)
{
  struct thread *cur = thread_current ();
  cur->exit_status = -1;
  printf ("%s: exit(%d)\n", cur->name, -1);
  process_exit ();
  thread_exit ();
}

/* Helper function to check if pointer is valid - this is importent for safety */
/* We need to make sure user can't crash kernel with bad pointers */
static bool
is_valid_ptr (const void *ptr)
{
  /* Check if pointer is in user space - kernel pointers are not allowed */
  if (ptr == NULL || !is_user_vaddr (ptr))
    return false;
  
  /* Check if page is mapped - if not mapped then it will cause page fault */
  struct thread *cur = thread_current ();
  if (cur->pagedir == NULL)
    return false;
  
  return pagedir_get_page (cur->pagedir, ptr) != NULL;
}

/* Check if string pointer is valid and null terminated */
static bool
is_valid_string (const char *str)
{
  if (!is_valid_ptr (str))
    return false;
  
  /* Check each character until we find null terminator */
  /* Limit to reasonable string length to avoid infinite loop */
  const char *p = str;
  int max_len = PGSIZE * 2;  /* Allow strings up to 2 pages */
  
  while (max_len-- > 0)
    {
      if (!is_valid_ptr (p))
        return false;
      if (*p == '\0')
        return true;
      p++;
    }
  
  return false;  /* String too long or not null-terminated */
}

/* Get a byte from user memory - helper function */
/* This safely reads from user space and handles page faults */
static int
get_user (const uint8_t *uaddr)
{
  /* Check if address is valid */
  if (!is_valid_ptr (uaddr))
    return -1;
  
  /* Read the byte */
  return (int) *uaddr;
}

/* Put a byte to user memory - helper function */
/* This safely writes to user space and handles page faults */
static bool
put_user (uint8_t *udst, uint8_t byte)
{
  /* Check if address is valid and writable */
  if (!is_valid_ptr (udst))
    return false;
  
  /* Write the byte */
  *udst = byte;
  return true;
}

/* Get an integer from user memory - helper function */
/* This safely reads from user space using kernel mapping */
static int
get_user_int (const int *uaddr)
{
  struct thread *cur = thread_current ();
  void *kaddr = pagedir_get_page (cur->pagedir, (const void *) uaddr);
  if (kaddr == NULL)
    return 0;  /* Invalid address */
  return *((int *) kaddr);
}

/* System call handler - this handles all system calls from user programs */
/* When user program calls a syscall, it comes here and we figure out what to do */
static void
syscall_handler (struct intr_frame *f) 
{
  int syscall_num;
  int arg1, arg2, arg3;
  
  /* First check if stack pointer is valid - this is important for safety */
  if (!is_valid_ptr ((void *) f->esp))
    {
      exit_with_error ();
      return;
    }
  
  /* Get system call number from stack - it's at the top of stack */
  /* We need to safely read from user memory */
  syscall_num = get_user_int ((const int *) f->esp);
  
  /* Get arguments from stack if needed */
  switch (syscall_num)
    {
    case SYS_HALT:
      shutdown_power_off ();
      break;
      
    case SYS_EXIT:
      /* Get exit status from stack */
      if (!is_valid_ptr ((void *) (f->esp + 4)))
        {
          exit_with_error ();
          return;
        }
      arg1 = get_user_int ((const int *) (f->esp + 4));
      {
        struct thread *cur = thread_current ();
        cur->exit_status = arg1;
        printf ("%s: exit(%d)\n", cur->name, arg1);  /* Print exit message */
        process_exit ();  /* Clean up resources and signal parent */
        thread_exit ();  /* Exit the thread */
      }
      break;
      
    case SYS_EXEC:
      /* Get file name pointer from stack */
      if (!is_valid_ptr ((void *) (f->esp + 4)))
        {
          exit_with_error ();
          return;
        }
      arg1 = get_user_int ((const int *) (f->esp + 4));
      if (!is_valid_string ((const char *) arg1))
        {
          exit_with_error ();
          return;
        }
      f->eax = process_execute ((const char *) arg1);
      break;
      
    case SYS_WAIT:
      /* Get pid from stack */
      if (!is_valid_ptr ((void *) (f->esp + 4)))
        {
          f->eax = -1;
          return;
        }
      arg1 = get_user_int ((const int *) (f->esp + 4));
      f->eax = process_wait ((tid_t) arg1);
      break;
      
    case SYS_CREATE:
      /* Get file name and size from stack */
      if (!is_valid_ptr ((void *) (f->esp + 4)) || !is_valid_ptr ((void *) (f->esp + 8)))
        {
          exit_with_error ();
          return;
        }
      arg1 = get_user_int ((const int *) (f->esp + 4));
      arg2 = get_user_int ((const int *) (f->esp + 8));
      if (!is_valid_string ((const char *) arg1))
        {
          exit_with_error ();
          return;
        }
      f->eax = filesys_create ((const char *) arg1, (unsigned) arg2);
      break;
      
    case SYS_REMOVE:
      /* Get file name from stack */
      if (!is_valid_ptr ((void *) (f->esp + 4)))
        {
          exit_with_error ();
          return;
        }
      arg1 = get_user_int ((const int *) (f->esp + 4));
      if (!is_valid_string ((const char *) arg1))
        {
          exit_with_error ();
          return;
        }
      f->eax = filesys_remove ((const char *) arg1);
      break;
      
    case SYS_OPEN:
      /* Get file name from stack */
      if (!is_valid_ptr ((void *) (f->esp + 4)))
        {
          exit_with_error ();
          return;
        }
      arg1 = get_user_int ((const int *) (f->esp + 4));
      if (!is_valid_string ((const char *) arg1))
        {
          exit_with_error ();
          return;
        }
      {
        struct file *file = filesys_open ((const char *) arg1);
        struct thread *cur = thread_current ();
        int fd;
        
        if (file == NULL)
          {
            f->eax = -1;
            return;
          }
        
        /* Find free file descriptor - we start from 2 because 0 and 1 are stdin/stdout */
        for (fd = 2; fd < 128; fd++)
          {
            if (cur->file_descriptors[fd] == NULL)
              {
                cur->file_descriptors[fd] = file;  /* Store the file pointer in our table */
                f->eax = fd;  /* Return the file descriptor number */
                return;
              }
          }
        
        /* No free fd - we ran out of file descriptors */
        file_close (file);
        f->eax = -1;
      }
      break;
      
    case SYS_FILESIZE:
      /* Get file descriptor from stack */
      if (!is_valid_ptr ((void *) (f->esp + 4)))
        {
          exit_with_error ();
          return;
        }
      arg1 = get_user_int ((const int *) (f->esp + 4));
      {
        struct thread *cur = thread_current ();
        if (arg1 < 2 || arg1 >= 128 || cur->file_descriptors[arg1] == NULL)
          {
            f->eax = -1;
            return;
          }
        f->eax = file_length (cur->file_descriptors[arg1]);
      }
      break;
      
    case SYS_READ:
      /* Get fd, buffer, and size from stack */
      if (!is_valid_ptr ((void *) (f->esp + 4)) || 
          !is_valid_ptr ((void *) (f->esp + 8)) ||
          !is_valid_ptr ((void *) (f->esp + 12)))
        {
          exit_with_error ();
          return;
        }
      arg1 = get_user_int ((const int *) (f->esp + 4));
      arg2 = get_user_int ((const int *) (f->esp + 8));
      arg3 = get_user_int ((const int *) (f->esp + 12));
      {
        struct thread *cur = thread_current ();
        void *buffer = (void *) arg2;
        unsigned size = (unsigned) arg3;
        int bytes_read = 0;
        
        /* Validate buffer */
        if (size > 0 && (!is_valid_ptr (buffer) || 
            !is_valid_ptr ((void *) ((char *) buffer + size - 1))))
          {
            exit_with_error ();
            return;
          }
        
        if (arg1 == 0)  /* stdin - file descriptor 0 means read from keyboard */
          {
            int i;
            for (i = 0; i < (int) size; i++)
              {
                char c = input_getc ();  /* Get one character from keyboard */
                if (!put_user ((uint8_t *) ((char *) buffer + i), c))  /* Put it in user buffer */
                  {
                    exit_with_error ();  /* Error if we can't write to user memory */
                    return;
                  }
                bytes_read++;
              }
            f->eax = bytes_read;  /* Return how many bytes we read */
            return;
          }
        
        if (arg1 < 2 || arg1 >= 128 || cur->file_descriptors[arg1] == NULL)
          {
            f->eax = -1;
            return;
          }
        
        /* Read from file into a temporary kernel buffer, then copy to user */
        uint8_t *kbuffer = palloc_get_page (0);
        if (kbuffer == NULL)
          {
            f->eax = -1;
            return;
          }
        
        bytes_read = 0;
        while (size > 0)
          {
            size_t chunk_size = size > PGSIZE ? PGSIZE : size;
            int read_bytes = file_read (cur->file_descriptors[arg1], kbuffer, chunk_size);
            
            if (read_bytes <= 0)
              break;
            
            /* Copy from kernel buffer to user buffer */
            int i;
            for (i = 0; i < read_bytes; i++)
              {
                if (!put_user ((uint8_t *) buffer + bytes_read + i, kbuffer[i]))
                  {
                    palloc_free_page (kbuffer);
                    exit_with_error ();
                    return;
                  }
              }
            
            bytes_read += read_bytes;
            size -= read_bytes;
            
            if (read_bytes < (int) chunk_size)
              break;  /* EOF */
          }
        
        palloc_free_page (kbuffer);
        f->eax = bytes_read;
      }
      break;
      
    case SYS_WRITE:
      /* Get fd, buffer, and size from stack */
      if (!is_valid_ptr ((void *) (f->esp + 4)) || 
          !is_valid_ptr ((void *) (f->esp + 8)) ||
          !is_valid_ptr ((void *) (f->esp + 12)))
        {
          exit_with_error ();
          return;
        }
      arg1 = get_user_int ((const int *) (f->esp + 4));
      arg2 = get_user_int ((const int *) (f->esp + 8));
      arg3 = get_user_int ((const int *) (f->esp + 12));
      {
        struct thread *cur = thread_current ();
        void *buffer = (void *) arg2;
        unsigned size = (unsigned) arg3;
        int bytes_written = 0;
        
        /* Validate buffer */
        if (size > 0 && (!is_valid_ptr (buffer) || 
            !is_valid_ptr ((void *) ((char *) buffer + size - 1))))
          {
            exit_with_error ();
            return;
          }
        
        if (arg1 == 1)  /* stdout - file descriptor 1 means write to screen */
          {
            int i;
            for (i = 0; i < (int) size; i++)
              {
                char c;
                int result = get_user ((uint8_t *) ((char *) buffer + i));  /* Get byte from user memory */
                if (result < 0)
                  {
                    exit_with_error ();  /* Error reading from user memory */
                    return;
                  }
                c = (char) result;
                putchar (c);  /* Print the character to screen */
                bytes_written++;
              }
            f->eax = bytes_written;  /* Return how many bytes we wrote */
            return;
          }
        
        if (arg1 < 2 || arg1 >= 128 || cur->file_descriptors[arg1] == NULL)
          {
            f->eax = -1;
            return;
          }
        
        /* Write to file from a temporary kernel buffer */
        uint8_t *kbuffer = palloc_get_page (0);
        if (kbuffer == NULL)
          {
            f->eax = -1;
            return;
          }
        
        bytes_written = 0;
        while (size > 0)
          {
            size_t chunk_size = size > PGSIZE ? PGSIZE : size;
            
            /* Copy from user buffer to kernel buffer */
            int i;
            for (i = 0; i < (int) chunk_size; i++)
              {
                int result = get_user ((uint8_t *) buffer + bytes_written + i);
                if (result < 0)
                  {
                    palloc_free_page (kbuffer);
                    exit_with_error ();
                    return;
                  }
                kbuffer[i] = (uint8_t) result;
              }
            
            int written = file_write (cur->file_descriptors[arg1], kbuffer, chunk_size);
            if (written <= 0)
              break;
            
            bytes_written += written;
            size -= written;
            
            if (written < (int) chunk_size)
              break;
          }
        
        palloc_free_page (kbuffer);
        f->eax = bytes_written;
      }
      break;
      
    case SYS_SEEK:
      /* Get fd and position from stack */
      if (!is_valid_ptr ((void *) (f->esp + 4)) || 
          !is_valid_ptr ((void *) (f->esp + 8)))
        {
          exit_with_error ();
          return;
        }
      arg1 = get_user_int ((const int *) (f->esp + 4));
      arg2 = get_user_int ((const int *) (f->esp + 8));
      {
        struct thread *cur = thread_current ();
        if (arg1 < 2 || arg1 >= 128 || cur->file_descriptors[arg1] == NULL)
          return;
        file_seek (cur->file_descriptors[arg1], (unsigned) arg2);
      }
      break;
      
    case SYS_TELL:
      /* Get fd from stack */
      if (!is_valid_ptr ((void *) (f->esp + 4)))
        {
          exit_with_error ();
          return;
        }
      arg1 = get_user_int ((const int *) (f->esp + 4));
      {
        struct thread *cur = thread_current ();
        if (arg1 < 2 || arg1 >= 128 || cur->file_descriptors[arg1] == NULL)
          {
            f->eax = -1;
            return;
          }
        f->eax = file_tell (cur->file_descriptors[arg1]);
      }
      break;
      
    case SYS_CLOSE:
      /* Get fd from stack */
      if (!is_valid_ptr ((void *) (f->esp + 4)))
        {
          return;
        }
      arg1 = get_user_int ((const int *) (f->esp + 4));
      {
        struct thread *cur = thread_current ();
        if (arg1 < 2 || arg1 >= 128 || cur->file_descriptors[arg1] == NULL)
          return;
        file_close (cur->file_descriptors[arg1]);
        cur->file_descriptors[arg1] = NULL;
      }
      break;
      
    default:
      /* Unknown system call - exit the process */
      exit_with_error ();
      break;
    }
}

void
syscall_init (void) 
{
  intr_register_int (0x30, 3, INTR_ON, syscall_handler, "syscall");
}
