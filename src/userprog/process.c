#include "userprog/process.h"
#include <debug.h>
#include <inttypes.h>
#include <round.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "userprog/gdt.h"
#include "userprog/pagedir.h"
#include "userprog/tss.h"
#include "filesys/directory.h"
#include "filesys/file.h"
#include "filesys/filesys.h"
#include "threads/flags.h"
#include "threads/init.h"
#include "threads/interrupt.h"
#include "threads/palloc.h"
#include "threads/thread.h"
#include "threads/vaddr.h"

/* Structure to store exit status of a child process */
struct child_status
{
  tid_t tid;                      /* Thread ID of the child */
  int exit_status;                /* Exit status */
  bool has_exited;                /* Whether child has exited */
  bool parent_waiting;            /* Whether parent called wait */
  bool valid;                     /* Whether this structure is still valid (not freed) */
  struct semaphore wait_sema;     /* Semaphore for waiting */
  struct list_elem elem;          /* List element for parent's list */
};

struct start_process_args
{
  char *file_name;
  struct thread *parent;
  struct child_status *status;
};

static thread_func start_process NO_RETURN;
static bool load (const char *file_name, void (**eip) (void), void **esp, const char *cmdline);
static bool setup_stack (void **esp, const char *cmdline);

/* Starts a new thread running a user program loaded from
   FILENAME.  The new thread may be scheduled (and may even exit)
   before process_execute() returns.  Returns the new process's
   thread id, or TID_ERROR if the thread cannot be created. */
tid_t
process_execute (const char *file_name) 
{
  char *fn_copy;
  char *prog_name;
  char *save_ptr;
  tid_t tid;
  struct thread *cur = thread_current ();
  struct start_process_args *args;
  struct child_status *child_status;

  /* Allocate child status structure */
  child_status = malloc(sizeof(struct child_status));
  if (child_status == NULL)
    return TID_ERROR;
  
  sema_init(&child_status->wait_sema, 0);
  child_status->has_exited = false;
  child_status->parent_waiting = false;
  child_status->valid = true;
  child_status->exit_status = 0;

  /* Allocate memory for arguments */
  args = palloc_get_page (0);
  if (args == NULL)
    {
      free(child_status);
      return TID_ERROR;
    }
  
  /* Make a copy of FILE_NAME */
  fn_copy = palloc_get_page (0);
  if (fn_copy == NULL)
    {
      palloc_free_page (args);
      free(child_status);
      return TID_ERROR;
    }
  strlcpy (fn_copy, file_name, PGSIZE);
  
  /* Extract program name for thread name */
  prog_name = palloc_get_page (0);
  if (prog_name == NULL)
    {
      palloc_free_page (fn_copy);
      palloc_free_page (args);
      free(child_status);
      return TID_ERROR;
    }
  strlcpy (prog_name, file_name, PGSIZE);
  prog_name = strtok_r (prog_name, " ", &save_ptr);
  
  args->file_name = fn_copy;
  args->parent = cur;
  args->status = child_status;

  /* Create a new thread to execute FILE_NAME. */
  tid = thread_create (prog_name, PRI_DEFAULT, start_process, args);
  palloc_free_page (prog_name);  /* Free program name copy */
  
  if (tid == TID_ERROR)
    {
      palloc_free_page (fn_copy);
      palloc_free_page (args);
      free(child_status);
      return TID_ERROR;
    }
  
  child_status->tid = tid;
  list_push_back(&cur->child_list, &child_status->elem);
  
  /* Wait for child to finish loading */
  sema_down (&cur->load_sema);
  
  /* Check if load was successful */
  if (!cur->load_success)
    {
      tid = TID_ERROR;
    }
  
  return tid;
}

/* A thread function that loads a user process and starts it
   running. */
static void
start_process (void *args_)
{
  struct start_process_args *args = args_;
  char *file_name = args->file_name;
  struct thread *parent = args->parent;
  struct child_status *status = args->status;
  char *cmdline_copy;
  char *save_ptr;
  char *program_name;
  struct intr_frame if_;
  bool success;
  struct thread *cur = thread_current ();
  
  /* Save child_status pointer so we can access it in process_exit */
  cur->parent = parent;
  cur->child_status = status;
  
  /* Parse the command line to get program name and arguments */
  cmdline_copy = palloc_get_page (0);
  if (cmdline_copy == NULL)
    {
      parent->load_success = false;
      sema_up (&parent->load_sema);
      palloc_free_page (file_name);
      palloc_free_page (args);
      thread_exit ();
    }
  strlcpy (cmdline_copy, file_name, PGSIZE);
  
  /* Extract program name (first token) */
  program_name = strtok_r (cmdline_copy, " ", &save_ptr);
  if (program_name == NULL)
    {
      parent->load_success = false;
      sema_up (&parent->load_sema);
      palloc_free_page (cmdline_copy);
      palloc_free_page (file_name);
      palloc_free_page (args);
      thread_exit ();
    }

  /* Initialize interrupt frame and load executable. */
  memset (&if_, 0, sizeof if_);
  if_.gs = if_.fs = if_.es = if_.ds = if_.ss = SEL_UDSEG;
  if_.cs = SEL_UCSEG;
  if_.eflags = FLAG_IF | FLAG_MBS;
  success = load (program_name, &if_.eip, &if_.esp, file_name);

  /* Signal parent that load is complete */
  parent->load_success = success;
  sema_up (&parent->load_sema);
  
  /* Now we can free the temporary memory */
  palloc_free_page (cmdline_copy);
  palloc_free_page (file_name);
  palloc_free_page (args);
  
  if (!success) 
    {
      thread_exit ();
    }

  /* Start the user process by simulating a return from an
     interrupt, implemented by intr_exit (in
     threads/intr-stubs.S).  Because intr_exit takes all of its
     arguments on the stack in the form of a `struct intr_frame',
     we just point the stack pointer (%esp) to our stack frame
     and jump to it. */
  asm volatile ("movl %0, %%esp; jmp intr_exit" : : "g" (&if_) : "memory");
  NOT_REACHED ();
}

/* Waits for thread TID to die and returns its exit status.  If
   it was terminated by the kernel (i.e. killed due to an
   exception), returns -1.  If TID is invalid or if it was not a
   child of the calling process, or if process_wait() has already
   been successfully called for the given TID, returns -1
   immediately, without waiting. */
int
process_wait (tid_t child_tid) 
{
  struct thread *cur = thread_current ();
  struct child_status *child_status = NULL;
  int exit_status;
  
  /* Find child_status by TID in our child_list */
  struct list_elem *e;
  for (e = list_begin (&cur->child_list); e != list_end (&cur->child_list); e = list_next (e))
    {
      struct child_status *cs = list_entry (e, struct child_status, elem);
      if (cs->tid == child_tid)
        {
          child_status = cs;
          break;
        }
    }
  
  /* If not found, return -1 (not a child or already waited on) */
  if (child_status == NULL)
    {
      return -1;
    }
  
  /* Remove from list immediately - we can only wait once */
  list_remove (&child_status->elem);
  
  /* Mark that parent is waiting */
  child_status->parent_waiting = true;
  
  /* Wait for child to signal us (child will call sema_up when done) */
  sema_down (&child_status->wait_sema);
  
  /* Get exit status */
  exit_status = child_status->exit_status;
  
  /* Free the child_status structure (child has exited and marked it for cleanup) */
  free (child_status);
  
  return exit_status;
}

/* Free the current process's resources. */
void
process_exit (void)
{
  struct thread *cur = thread_current ();
  uint32_t *pd;
  int i;

  /* Update child_status if we have one (i.e., if we have a parent) */
  if (cur->child_status != NULL)
    {
      /* Update the status */
      cur->child_status->exit_status = cur->exit_status;
      cur->child_status->has_exited = true;
      
      /* Signal parent (if waiting or will wait later) */
      sema_up (&cur->child_status->wait_sema);
      
      /* If parent_waiting is false, parent might free this before we return
         But that's OK because we're done using it */
    }

  /* Clean up child_status structures for our children */
  while (!list_empty (&cur->child_list))
    {
      struct list_elem *e = list_pop_front (&cur->child_list);
      struct child_status *cs = list_entry (e, struct child_status, elem);
      
      /* Only free if child has already exited
         Otherwise, child will free it when it exits */
      if (cs->has_exited)
        {
          free (cs);
        }
      else
        {
          /* Child is still running - mark as invalid
             Child will NOT free this (we leak it to avoid use-after-free) */
          cs->valid = false;
        }
    }

  /* Close all open file descriptors - this is important to free resources */
  for (i = 0; i < 128; i++)
    {
      if (cur->file_descriptors[i] != NULL)
        {
          file_close (cur->file_descriptors[i]);
          cur->file_descriptors[i] = NULL;
        }
    }

  /* Close the executable file and allow writes to it again */
  if (cur->executable != NULL)
    {
      file_allow_write (cur->executable);
      file_close (cur->executable);
      cur->executable = NULL;
    }

  /* Destroy the current process's page directory and switch back
     to the kernel-only page directory. */
  pd = cur->pagedir;
  if (pd != NULL) 
    {
      /* Correct ordering here is crucial.  We must set
         cur->pagedir to NULL before switching page directories,
         so that a timer interrupt can't switch back to the
         process page directory.  We must activate the base page
         directory before destroying the process's page
         directory, or our active page directory will be one
         that's been freed (and cleared). */
      cur->pagedir = NULL;
      pagedir_activate (NULL);
      pagedir_destroy (pd);
    }
}

/* Sets up the CPU for running user code in the current
   thread.
   This function is called on every context switch. */
void
process_activate (void)
{
  struct thread *t = thread_current ();

  /* Activate thread's page tables. */
  pagedir_activate (t->pagedir);

  /* Set thread's kernel stack for use in processing
     interrupts. */
  tss_update ();
}

/* We load ELF binaries.  The following definitions are taken
   from the ELF specification, [ELF1], more-or-less verbatim.  */

/* ELF types.  See [ELF1] 1-2. */
typedef uint32_t Elf32_Word, Elf32_Addr, Elf32_Off;
typedef uint16_t Elf32_Half;

/* For use with ELF types in printf(). */
#define PE32Wx PRIx32   /* Print Elf32_Word in hexadecimal. */
#define PE32Ax PRIx32   /* Print Elf32_Addr in hexadecimal. */
#define PE32Ox PRIx32   /* Print Elf32_Off in hexadecimal. */
#define PE32Hx PRIx16   /* Print Elf32_Half in hexadecimal. */

/* Executable header.  See [ELF1] 1-4 to 1-8.
   This appears at the very beginning of an ELF binary. */
struct Elf32_Ehdr
  {
    unsigned char e_ident[16];
    Elf32_Half    e_type;
    Elf32_Half    e_machine;
    Elf32_Word    e_version;
    Elf32_Addr    e_entry;
    Elf32_Off     e_phoff;
    Elf32_Off     e_shoff;
    Elf32_Word    e_flags;
    Elf32_Half    e_ehsize;
    Elf32_Half    e_phentsize;
    Elf32_Half    e_phnum;
    Elf32_Half    e_shentsize;
    Elf32_Half    e_shnum;
    Elf32_Half    e_shstrndx;
  };

/* Program header.  See [ELF1] 2-2 to 2-4.
   There are e_phnum of these, starting at file offset e_phoff
   (see [ELF1] 1-6). */
struct Elf32_Phdr
  {
    Elf32_Word p_type;
    Elf32_Off  p_offset;
    Elf32_Addr p_vaddr;
    Elf32_Addr p_paddr;
    Elf32_Word p_filesz;
    Elf32_Word p_memsz;
    Elf32_Word p_flags;
    Elf32_Word p_align;
  };

/* Values for p_type.  See [ELF1] 2-3. */
#define PT_NULL    0            /* Ignore. */
#define PT_LOAD    1            /* Loadable segment. */
#define PT_DYNAMIC 2            /* Dynamic linking info. */
#define PT_INTERP  3            /* Name of dynamic loader. */
#define PT_NOTE    4            /* Auxiliary info. */
#define PT_SHLIB   5            /* Reserved. */
#define PT_PHDR    6            /* Program header table. */
#define PT_STACK   0x6474e551   /* Stack segment. */

/* Flags for p_flags.  See [ELF3] 2-3 and 2-4. */
#define PF_X 1          /* Executable. */
#define PF_W 2          /* Writable. */
#define PF_R 4          /* Readable. */

static bool validate_segment (const struct Elf32_Phdr *, struct file *);
static bool load_segment (struct file *file, off_t ofs, uint8_t *upage,
                          uint32_t read_bytes, uint32_t zero_bytes,
                          bool writable);

/* Loads an ELF executable from FILE_NAME into the current thread.
   Stores the executable's entry point into *EIP
   and its initial stack pointer into *ESP.
   Returns true if successful, false otherwise. */
bool
load (const char *file_name, void (**eip) (void), void **esp, const char *cmdline) 
{
  struct thread *t = thread_current ();
  struct Elf32_Ehdr ehdr;
  struct file *file = NULL;
  off_t file_ofs;
  bool success = false;
  int i;

  /* Allocate and activate page directory. */
  t->pagedir = pagedir_create ();
  if (t->pagedir == NULL) 
    goto done;
  process_activate ();

  /* Open executable file. */
  file = filesys_open (file_name);
  if (file == NULL) 
    {
      printf ("load: %s: open failed\n", file_name);
      goto done; 
    }

  /* Deny writes to the executable file */
  file_deny_write (file);
  t->executable = file;

  /* Read and verify executable header. */
  if (file_read (file, &ehdr, sizeof ehdr) != sizeof ehdr
      || memcmp (ehdr.e_ident, "\177ELF\1\1\1", 7)
      || ehdr.e_type != 2
      || ehdr.e_machine != 3
      || ehdr.e_version != 1
      || ehdr.e_phentsize != sizeof (struct Elf32_Phdr)
      || ehdr.e_phnum > 1024) 
    {
      printf ("load: %s: error loading executable\n", file_name);
      goto done; 
    }

  /* Read program headers. */
  file_ofs = ehdr.e_phoff;
  for (i = 0; i < ehdr.e_phnum; i++) 
    {
      struct Elf32_Phdr phdr;

      if (file_ofs < 0 || file_ofs > file_length (file))
        goto done;
      file_seek (file, file_ofs);

      if (file_read (file, &phdr, sizeof phdr) != sizeof phdr)
        goto done;
      file_ofs += sizeof phdr;
      switch (phdr.p_type) 
        {
        case PT_NULL:
        case PT_NOTE:
        case PT_PHDR:
        case PT_STACK:
        default:
          /* Ignore this segment. */
          break;
        case PT_DYNAMIC:
        case PT_INTERP:
        case PT_SHLIB:
          goto done;
        case PT_LOAD:
          if (validate_segment (&phdr, file)) 
            {
              bool writable = (phdr.p_flags & PF_W) != 0;
              uint32_t file_page = phdr.p_offset & ~PGMASK;
              uint32_t mem_page = phdr.p_vaddr & ~PGMASK;
              uint32_t page_offset = phdr.p_vaddr & PGMASK;
              uint32_t read_bytes, zero_bytes;
              if (phdr.p_filesz > 0)
                {
                  /* Normal segment.
                     Read initial part from disk and zero the rest. */
                  read_bytes = page_offset + phdr.p_filesz;
                  zero_bytes = (ROUND_UP (page_offset + phdr.p_memsz, PGSIZE)
                                - read_bytes);
                }
              else 
                {
                  /* Entirely zero.
                     Don't read anything from disk. */
                  read_bytes = 0;
                  zero_bytes = ROUND_UP (page_offset + phdr.p_memsz, PGSIZE);
                }
              if (!load_segment (file, file_page, (void *) mem_page,
                                 read_bytes, zero_bytes, writable))
                goto done;
            }
          else
            goto done;
          break;
        }
    }

  /* Set up stack with command line arguments. */
  if (!setup_stack (esp, cmdline))
    goto done;

  /* Start address. */
  *eip = (void (*) (void)) ehdr.e_entry;

  success = true;

 done:
  /* We arrive here whether the load is successful or not. */
  /* Don't close the file - we need to keep it open to maintain deny_write */
  if (!success && file != NULL)
    {
      file_close (file);
      t->executable = NULL;
    }
  return success;
}

/* load() helpers. */

static bool install_page (void *upage, void *kpage, bool writable);

/* Checks whether PHDR describes a valid, loadable segment in
   FILE and returns true if so, false otherwise. */
static bool
validate_segment (const struct Elf32_Phdr *phdr, struct file *file) 
{
  /* p_offset and p_vaddr must have the same page offset. */
  if ((phdr->p_offset & PGMASK) != (phdr->p_vaddr & PGMASK)) 
    return false; 

  /* p_offset must point within FILE. */
  if (phdr->p_offset > (Elf32_Off) file_length (file)) 
    return false;

  /* p_memsz must be at least as big as p_filesz. */
  if (phdr->p_memsz < phdr->p_filesz) 
    return false; 

  /* The segment must not be empty. */
  if (phdr->p_memsz == 0)
    return false;
  
  /* The virtual memory region must both start and end within the
     user address space range. */
  if (!is_user_vaddr ((void *) phdr->p_vaddr))
    return false;
  if (!is_user_vaddr ((void *) (phdr->p_vaddr + phdr->p_memsz)))
    return false;

  /* The region cannot "wrap around" across the kernel virtual
     address space. */
  if (phdr->p_vaddr + phdr->p_memsz < phdr->p_vaddr)
    return false;

  /* Disallow mapping page 0.
     Not only is it a bad idea to map page 0, but if we allowed
     it then user code that passed a null pointer to system calls
     could quite likely panic the kernel by way of null pointer
     assertions in memcpy(), etc. */
  if (phdr->p_vaddr < PGSIZE)
    return false;

  /* It's okay. */
  return true;
}

/* Loads a segment starting at offset OFS in FILE at address
   UPAGE.  In total, READ_BYTES + ZERO_BYTES bytes of virtual
   memory are initialized, as follows:

        - READ_BYTES bytes at UPAGE must be read from FILE
          starting at offset OFS.

        - ZERO_BYTES bytes at UPAGE + READ_BYTES must be zeroed.

   The pages initialized by this function must be writable by the
   user process if WRITABLE is true, read-only otherwise.

   Return true if successful, false if a memory allocation error
   or disk read error occurs. */
static bool
load_segment (struct file *file, off_t ofs, uint8_t *upage,
              uint32_t read_bytes, uint32_t zero_bytes, bool writable) 
{
  ASSERT ((read_bytes + zero_bytes) % PGSIZE == 0);
  ASSERT (pg_ofs (upage) == 0);
  ASSERT (ofs % PGSIZE == 0);

  file_seek (file, ofs);
  while (read_bytes > 0 || zero_bytes > 0) 
    {
      /* Calculate how to fill this page.
         We will read PAGE_READ_BYTES bytes from FILE
         and zero the final PAGE_ZERO_BYTES bytes. */
      size_t page_read_bytes = read_bytes < PGSIZE ? read_bytes : PGSIZE;
      size_t page_zero_bytes = PGSIZE - page_read_bytes;

      /* Get a page of memory. */
      uint8_t *kpage = palloc_get_page (PAL_USER);
      if (kpage == NULL)
        return false;

      /* Load this page. */
      if (file_read (file, kpage, page_read_bytes) != (int) page_read_bytes)
        {
          palloc_free_page (kpage);
          return false; 
        }
      memset (kpage + page_read_bytes, 0, page_zero_bytes);

      /* Add the page to the process's address space. */
      if (!install_page (upage, kpage, writable)) 
        {
          palloc_free_page (kpage);
          return false; 
        }

      /* Advance. */
      read_bytes -= page_read_bytes;
      zero_bytes -= page_zero_bytes;
      upage += PGSIZE;
    }
  return true;
}

/* Create a minimal stack by mapping a zeroed page at the top of
   user virtual memory and push command line arguments on it. 
   This is a beginner level implementation so we do it step by step.
   The stack layout is: return_addr, argc, argv, argv[0], argv[1], ..., strings */
static bool
setup_stack (void **esp, const char *cmdline) 
{
  uint8_t *kpage;
  bool success = false;
  char *token;
  char *save_ptr;
  char *cmdline_copy;
  int argc = 0;
  char *argv_strings[128];  /* store the actual strings */
  uint32_t argv_addrs[128];  /* store addresses of strings */
  int i;
  uint32_t *stack_ptr;
  char *str_ptr;
  size_t total_len = 0;
  size_t str_len;
  uint32_t argv_ptr_addr;

  kpage = palloc_get_page (PAL_USER | PAL_ZERO);
  if (kpage == NULL) 
    return false;
    
  success = install_page (((uint8_t *) PHYS_BASE) - PGSIZE, kpage, true);
  if (!success)
    {
      palloc_free_page (kpage);
      return false;
    }

  /* Calculate offset - we're installing at PHYS_BASE - PGSIZE */
  uintptr_t user_page_start = (uintptr_t) PHYS_BASE - PGSIZE;
  uintptr_t offset_in_page = 0;
  
  /* Start from top of page and work backwards */
  /* We need to write to kernel page, but addresses should be user addresses */
  stack_ptr = (uint32_t *) (kpage + PGSIZE);
  
  /* If cmdline is NULL or empty, just push argc=0 */
  if (cmdline == NULL || *cmdline == '\0')
    {
      stack_ptr--;  /* fake return address */
      *stack_ptr = 0;
      stack_ptr--;  /* argc */
      *stack_ptr = 0;
      stack_ptr--;  /* argv pointer */
      *stack_ptr = 0;
      offset_in_page = (uintptr_t) stack_ptr - (uintptr_t) kpage;
      *esp = (void *) (user_page_start + offset_in_page);
      return true;
    }
  
  /* Make a copy of cmdline for tokenization - we need this to parse */
  cmdline_copy = palloc_get_page (0);
  if (cmdline_copy == NULL)
    {
      palloc_free_page (kpage);
      return false;
    }
  strlcpy (cmdline_copy, cmdline, PGSIZE);
  
  /* Parse arguments - split by spaces 
     We need to split the command line into separate arguments so we can push them on stack */
  token = strtok_r (cmdline_copy, " ", &save_ptr);
  while (token != NULL && argc < 127)
    {
      argv_strings[argc] = token;
      total_len += strlen (token) + 1;  /* +1 for null byte - strings need to be null terminated */
      argc++;
      token = strtok_r (NULL, " ", &save_ptr);  /* Get next token */
    }
  
  /* Calculate where strings will be stored (at bottom of stack page) */
  /* Start from top of kernel page */
  str_ptr = (char *) (kpage + PGSIZE);
  str_ptr -= total_len;
  /* Align to word boundary */
  str_ptr = (char *) ((uintptr_t) str_ptr & ~3);
  
  /* Copy strings to stack working backwards */
  for (i = argc - 1; i >= 0; i--)
    {
      str_len = strlen (argv_strings[i]) + 1;
      str_ptr -= str_len;
      memcpy (str_ptr, argv_strings[i], str_len);
      /* Store the USER address where this string is */
      offset_in_page = (uintptr_t) str_ptr - (uintptr_t) kpage;
      argv_addrs[i] = (uint32_t) (user_page_start + offset_in_page);
    }
  
  /* Now build the argv array on stack */
  stack_ptr = (uint32_t *) str_ptr;
  
  /* Push NULL terminator for argv array */
  stack_ptr--;
  *stack_ptr = 0;
  
  /* Push argv addresses backwards */
  for (i = argc - 1; i >= 0; i--)
    {
      stack_ptr--;
      *stack_ptr = argv_addrs[i];
    }
  
  /* Remember where argv array starts (user address) */
  offset_in_page = (uintptr_t) stack_ptr - (uintptr_t) kpage;
  argv_ptr_addr = (uint32_t) (user_page_start + offset_in_page);
  
  /* Push argv pointer (address of argv array) */
  stack_ptr--;
  *stack_ptr = argv_ptr_addr;
  
  /* Push argc */
  stack_ptr--;
  *stack_ptr = argc;
  
  /* Push fake return address */
  stack_ptr--;
  *stack_ptr = 0;
  
  /* Calculate final user stack pointer */
  offset_in_page = (uintptr_t) stack_ptr - (uintptr_t) kpage;
  *esp = (void *) (user_page_start + offset_in_page);
  
  palloc_free_page (cmdline_copy);
  return true;
}

/* Adds a mapping from user virtual address UPAGE to kernel
   virtual address KPAGE to the page table.
   If WRITABLE is true, the user process may modify the page;
   otherwise, it is read-only.
   UPAGE must not already be mapped.
   KPAGE should probably be a page obtained from the user pool
   with palloc_get_page().
   Returns true on success, false if UPAGE is already mapped or
   if memory allocation fails. */
static bool
install_page (void *upage, void *kpage, bool writable)
{
  struct thread *t = thread_current ();

  /* Verify that there's not already a page at that virtual
     address, then map our page there. */
  return (pagedir_get_page (t->pagedir, upage) == NULL
          && pagedir_set_page (t->pagedir, upage, kpage, writable));
}
