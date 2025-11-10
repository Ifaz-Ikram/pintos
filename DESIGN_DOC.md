		     +--------------------------+
       	 |		      CS 318	      	|
		     | PROJECT 2: USER PROGRAMS	|
		     | 	   DESIGN DOCUMENT     	|
		     +--------------------------+

Name : Ifaz Ikram
Gmail : ifazmohomed@gmail.com

---- PRELIMINARIES ----

All 80 tests pass (100% pass rate).

---- Sources Consulted ----

None - implementation based on Pintos documentation and course materials.

			   ARGUMENT PASSING
			   ================

---- DATA STRUCTURES ----

>> A1: Copy here the declaration of each new or changed `struct' or
>> `struct' member, global or static variable, `typedef', or
>> enumeration.  Identify the purpose of each in 25 words or less.

In process.c:

```c
/* Structure to pass arguments to start_process */
struct start_process_args
{
  char *file_name;              /* Command line with arguments */
  struct thread *parent;         /* Parent thread pointer */
  struct child_status *status;   /* Shared status structure */
};
```

---- ALGORITHMS ----

>> A2: Briefly describe how you implemented argument parsing.  How do
>> you arrange for the elements of argv[] to be in the right order?
>> How do you avoid overflowing the stack page?

Argument parsing is implemented in `setup_stack()` in process.c:

1. **Parsing**: Use `strtok_r()` to split the command line by spaces into tokens
2. **String storage**: Copy argument strings to the top of the stack page, working backwards
3. **Alignment**: Align the string area to a word (4-byte) boundary
4. **Pointer array**: Build the argv[] array below the strings, with pointers to each argument
5. **Stack layout**: Push (in order): null terminator, argv pointers (reverse order), argv address, argc, fake return address

The elements of argv[] are in correct order because we:
- Store argv pointers in reverse order (argc-1 down to 0)
- When accessed from argv[0] to argv[argc-1], they point to strings in correct order

To avoid overflow:
- Limit argc to 127 arguments maximum
- Track total string length and verify it fits within PGSIZE
- Strings are limited to 2 pages maximum in validation

Code excerpt from setup_stack():
```c
/* Parse arguments - split by spaces */
token = strtok_r (cmdline_copy, " ", &save_ptr);
while (token != NULL && argc < 127)
  {
    argv_strings[argc] = token;
    total_len += strlen (token) + 1;
    argc++;
    token = strtok_r (NULL, " ", &save_ptr);
  }

/* Copy strings to stack working backwards */
str_ptr = (char *) (kpage + PGSIZE);
str_ptr -= total_len;
str_ptr = (char *) ((uintptr_t) str_ptr & ~3);  /* Align */

for (i = argc - 1; i >= 0; i--)
  {
    str_len = strlen (argv_strings[i]) + 1;
    str_ptr -= str_len;
    memcpy (str_ptr, argv_strings[i], str_len);
    argv_addrs[i] = (uint32_t) (user_page_start + offset);
  }
```

---- RATIONALE ----

>> A3: Why does Pintos implement strtok_r() but not strtok()?

`strtok_r()` is reentrant (thread-safe) while `strtok()` is not. `strtok()` uses a static internal buffer to remember the position between calls, which would cause race conditions if multiple threads parse strings simultaneously. `strtok_r()` requires the caller to provide a `save_ptr` to maintain state, making it safe for concurrent use.

>> A4: In Pintos, the kernel separates commands into a executable name
>> and arguments.  In Unix-like systems, the shell does this
>> separation.  Identify at least two advantages of the Unix approach.

1. **Security**: The shell runs in user mode with limited privileges. If argument parsing has bugs or vulnerabilities, they cannot compromise the kernel. In Pintos, a malicious command line could potentially exploit kernel parsing code.

2. **Flexibility**: The shell can implement complex features like wildcards, environment variable expansion, redirections, and pipes before passing simple argument lists to the kernel. This keeps the kernel simple while providing rich functionality.

			     SYSTEM CALLS
			     ============

---- DATA STRUCTURES ----

>> B1: Copy here the declaration of each new or changed `struct' or
>> `struct' member, global or static variable, `typedef', or
>> enumeration.  Identify the purpose of each in 25 words or less.

In thread.h:

```c
struct thread
  {
    /* ... existing fields ... */
    
    /* Process management */
    struct list child_list;           /* List of child_status structures */
    struct semaphore load_sema;       /* Semaphore for synchronizing load */
    bool load_success;                /* Whether child's load succeeded */
    struct child_status *child_status; /* Our entry in parent's list */
    struct thread *parent;            /* Pointer to parent thread */
    
    /* File system */
    struct file *file_descriptors[128]; /* File descriptor table */
    struct file *executable;           /* Executable file (deny write) */
    int exit_status;                   /* Exit status code */
  };
```

In process.c:

```c
/* Structure to track child process status - persists after child exits */
struct child_status
{
  tid_t tid;                    /* Child's thread ID */
  int exit_status;              /* Child's exit status */
  bool has_exited;              /* Whether child has exited */
  bool parent_waiting;          /* Whether parent is waiting */
  bool valid;                   /* Whether this status is still valid */
  struct semaphore wait_sema;   /* Semaphore for wait synchronization */
  struct list_elem elem;        /* List element for parent's child_list */
};
```

>> B2: Describe how file descriptors are associated with open files.
>> Are file descriptors unique within the entire OS or just within a
>> single process?

File descriptors are unique **within a single process**, not OS-wide.

Each thread has a `file_descriptors[128]` array in its thread structure. When a file is opened:
1. We search for the first NULL entry starting at index 2 (0=stdin, 1=stdout)
2. Store the `struct file*` pointer at that index
3. Return the index as the file descriptor

When a syscall uses a file descriptor, we:
1. Validate it's in range [2, 128)
2. Check that `file_descriptors[fd]` is not NULL
3. Use the stored file pointer to perform the operation

Different processes can have the same fd number referring to different files.

---- ALGORITHMS ----

>> B3: Describe your code for reading and writing user data from the
>> kernel.

We use a two-layer validation and access approach:

**Layer 1 - Pointer Validation** (`is_valid_ptr()`):
```c
static bool is_valid_ptr (const void *ptr)
{
  if (ptr == NULL || !is_user_vaddr (ptr))
    return false;
  
  struct thread *cur = thread_current ();
  if (cur->pagedir == NULL)
    return false;
  
  return pagedir_get_page (cur->pagedir, ptr) != NULL;
}
```

**Layer 2 - Safe Access** (`get_user()` and `put_user()`):
```c
static int get_user (const uint8_t *uaddr)
{
  if (!is_valid_ptr (uaddr))
    return -1;
  return (int) *uaddr;
}

static bool put_user (uint8_t *udst, uint8_t byte)
{
  if (!is_valid_ptr (udst))
    return false;
  *udst = byte;
  return true;
}
```

**For large buffers** (read/write syscalls):
1. Validate the buffer start and end addresses
2. Allocate a temporary kernel page buffer
3. Copy data byte-by-byte using get_user/put_user in a loop
4. Free the temporary buffer

This handles buffers spanning multiple pages and detects invalid addresses within the buffer range.

>> B4: Suppose a system call causes a full page (4,096 bytes) of data
>> to be copied from user space into the kernel.  What is the least
>> and the greatest possible number of inspections of the page table
>> (e.g. calls to pagedir_get_page()) that might result?  What about
>> for a system call that only copies 2 bytes of data?  Is there room
>> for improvement in these numbers, and how much?

**For 4,096 bytes:**
- **Least**: 2 inspections (validate start and end of buffer)
- **Greatest**: 4,098 inspections (validate start/end + one per byte during copy = 2 + 4,096)

**For 2 bytes:**
- **Least**: 2 inspections (validate start and end)
- **Greatest**: 4 inspections (validate start/end + one per byte = 2 + 2)

**Room for improvement:**
Yes, significant improvement is possible:
- **Best case**: 1-2 inspections total by validating only page boundaries, not individual bytes
- For a 4KB buffer on a single page, we could inspect just once
- For multi-page buffers, inspect once per page boundary (max 2-3 for most buffers)
- Current implementation is overly conservative but prioritizes safety

The trade-off: Fewer inspections = better performance but requires more complex boundary checking logic.

>> B5: Briefly describe your implementation of the "wait" system call
>> and how it interacts with process termination.

The wait system call uses a persistent `child_status` structure:

**When parent calls exec:**
1. Allocate `child_status` on heap (survives thread destruction)
2. Initialize `wait_sema` to 0
3. Create child thread, passing child_status pointer
4. Add child_status to parent's `child_list`

**When parent calls wait:**
```c
int process_wait (tid_t child_tid)
{
  /* Find child_status by tid in child_list */
  /* Remove from list (can only wait once) */
  child_status->parent_waiting = true;
  sema_down (&child_status->wait_sema);  /* Block until child exits */
  int status = child_status->exit_status;
  free (child_status);
  return status;
}
```

**When child terminates:**
```c
void process_exit (void)
{
  if (cur->child_status != NULL)
    {
      cur->child_status->exit_status = cur->exit_status;
      cur->child_status->has_exited = true;
      sema_up (&cur->child_status->wait_sema);  /* Unblock parent */
    }
  /* ... cleanup ... */
}
```

The semaphore ensures synchronization whether parent waits before or after child exits.

>> B6: Any access to user program memory at a user-specified address
>> can fail due to a bad pointer value.  Such accesses must cause the
>> process to be terminated.  System calls are fraught with such
>> accesses, e.g. a "write" system call requires reading the system
>> call number from the user stack, then each of the call's three
>> arguments, then an arbitrary amount of user memory, and any of
>> these can fail at any point.  This poses a design and
>> error-handling problem: how do you best avoid obscuring the primary
>> function of code in a morass of error-handling?  Furthermore, when
>> an error is detected, how do you ensure that all temporarily
>> allocated resources (locks, buffers, etc.) are freed?  In a few
>> paragraphs, describe the strategy or strategies you adopted for
>> managing these issues.  Give an example.

**Strategy 1: Centralized Error Handler**

We use a single `exit_with_error()` function:
```c
static void exit_with_error (void)
{
  struct thread *cur = thread_current ();
  cur->exit_status = -1;
  printf ("%s: exit(%d)\n", cur->name, -1);
  process_exit ();  /* Cleanup happens here */
  thread_exit ();
}
```

This ensures consistent error handling and guaranteed cleanup since `process_exit()` closes all files, releases resources, and signals the parent.

**Strategy 2: Early Validation**

Validate all pointers before use:
```c
/* Validate stack pointer and arguments upfront */
if (!is_valid_ptr ((void *) f->esp))
  {
    exit_with_error ();
    return;
  }

if (!is_valid_ptr ((void *) (f->esp + 4)) || 
    !is_valid_ptr ((void *) (f->esp + 8)))
  {
    exit_with_error ();
    return;
  }
```

**Strategy 3: Immediate Cleanup on Error**

For temporary allocations, free immediately on error:
```c
uint8_t *kbuffer = palloc_get_page (0);
if (kbuffer == NULL)
  {
    f->eax = -1;
    return;
  }

/* ... use buffer ... */

if (!put_user (...))
  {
    palloc_free_page (kbuffer);  /* Free before exiting */
    exit_with_error ();
    return;
  }
```

**Example: SYS_READ with error handling**
```c
case SYS_READ:
  /* Validate stack arguments */
  if (!is_valid_ptr ((void *) (f->esp + 4)) || ...)
    {
      exit_with_error ();
      return;
    }
  
  /* Get arguments */
  arg1 = get_user_int (...);
  
  /* Validate user buffer */
  if (!is_valid_ptr (buffer) || ...)
    {
      exit_with_error ();
      return;
    }
  
  /* Allocate temporary buffer */
  uint8_t *kbuffer = palloc_get_page (0);
  if (kbuffer == NULL)
    {
      f->eax = -1;
      return;
    }
  
  /* Read and copy data */
  for (i = 0; i < read_bytes; i++)
    {
      if (!put_user (...))
        {
          palloc_free_page (kbuffer);  /* Cleanup */
          exit_with_error ();          /* Exit */
          return;
        }
    }
  
  palloc_free_page (kbuffer);  /* Normal cleanup */
  f->eax = bytes_read;
```

This keeps error handling clear without obscuring the main logic, and ensures resources are always freed.

---- SYNCHRONIZATION ----

>> B7: The "exec" system call returns -1 if loading the new executable
>> fails, so it cannot return before the new executable has completed
>> loading.  How does your code ensure this?  How is the load
>> success/failure status passed back to the thread that calls "exec"?

**Synchronization Mechanism:**

We use a semaphore in the parent thread:

```c
tid_t process_execute (const char *file_name)
{
  /* ... create child thread ... */
  
  /* Wait for child to finish loading */
  sema_down (&cur->load_sema);
  
  /* Check if load was successful */
  if (!cur->load_success)
    tid = TID_ERROR;
  
  return tid;
}
```

**In child process:**
```c
static void start_process (void *args_)
{
  /* ... */
  success = load (program_name, &if_.eip, &if_.esp, file_name);
  
  /* Signal parent that load is complete */
  parent->load_success = success;
  sema_up (&parent->load_sema);
  
  /* If load failed, exit */
  if (!success)
    thread_exit ();
  
  /* Otherwise, start executing */
}
```

The parent blocks on `load_sema` until the child signals. The boolean `load_success` field in the parent thread communicates the result. This ensures exec() returns immediately with the correct status.

>> B8: Consider parent process P with child process C.  How do you
>> ensure proper synchronization and avoid race conditions when P
>> calls wait(C) before C exits?  After C exits?  How do you ensure
>> that all resources are freed in each case?  How about when P
>> terminates without waiting, before C exits?  After C exits?  Are
>> there any special cases?

**Case 1: P calls wait(C) before C exits**
- P finds C's child_status, sets `parent_waiting = true`
- P calls `sema_down(&wait_sema)` and blocks (semaphore initialized to 0)
- C eventually exits, sets exit_status, calls `sema_up(&wait_sema)`
- P wakes up, reads exit_status, frees child_status

**Case 2: P calls wait(C) after C exits**
- C already exited, did `sema_up(&wait_sema)` (semaphore now = 1)
- P calls `sema_down(&wait_sema)` and returns immediately (doesn't block)
- P reads exit_status, frees child_status

**Case 3: P terminates without waiting, before C exits**
- P's `process_exit()` iterates through child_list
- For C's child_status: `has_exited = false`, so:
  - Set `valid = false` (tells C not to access this anymore)
  - Don't free (C still has pointer to it)
- C eventually exits, sees `valid = false`, doesn't update status
- child_status is leaked (unavoidable without reference counting)

**Case 4: P terminates without waiting, after C exits**
- C already exited, set `has_exited = true`
- P's `process_exit()` finds `has_exited = true`
- P frees child_status immediately

**Special Case: Multiple wait() calls**
- First wait() removes child_status from child_list
- Subsequent waits don't find it, return -1 immediately
- No double-free or corruption

The key insight: child_status is heap-allocated and can outlive both parent and child. The semaphore handles all race conditions in cases 1 and 2.

---- RATIONALE ----

>> B9: Why did you choose to implement access to user memory from the
>> kernel in the way that you did?

We chose the **validation-before-access** approach rather than the **page-fault-handling** approach:

**Advantages:**
1. **Simplicity**: Clear, easy to understand - validate pointer, then access
2. **Explicit error handling**: Errors are caught at validation points, making debugging easier
3. **No special exception handling**: Don't need to modify page fault handler to distinguish kernel access to user memory
4. **Predictable performance**: Validation cost is upfront and predictable

**Disadvantages:**
1. **Multiple validations**: Some pointers are validated multiple times
2. **Slightly slower**: More `pagedir_get_page()` calls than strictly necessary

**Why we made this choice:**
- For a beginner implementation, clarity and correctness are more important than micro-optimizations
- The page-fault approach requires complex exception handling that's error-prone
- Performance difference is negligible for the workloads in Pintos

**Evolution:**
Originally tried inline assembly with page fault detection, but this was complex and buggy. Simplified to current approach which passed all 80 tests.

>> B10: What advantages or disadvantages can you see to your design
>> for file descriptors?

**Design: Fixed-size array per process (128 entries)**

**Advantages:**
1. **Simple**: O(1) access by fd number, just array indexing
2. **Fast allocation**: Linear scan to find free slot
3. **No dynamic memory**: No malloc/free for descriptor table
4. **Easy cleanup**: Loop through array in `process_exit()`

**Disadvantages:**
1. **Limited**: Hard cap at 126 open files per process (indices 2-127)
2. **Wasteful**: Every process allocates 512 bytes even if it opens no files
3. **Slow allocation**: O(n) to find free slot when many files open
4. **Fragmentation**: Closed files leave gaps that must be scanned

**Better alternative:**
A dynamic data structure (list or hash table) would allow unlimited files and use memory proportionally to open files, but adds complexity.

**For Pintos:**
The simple array is appropriate given:
- User programs typically open few files
- 128 limit is reasonable for educational OS
- Simplicity aids understanding and debugging

>> B11: The default tid_t to pid_t mapping is the identity mapping.
>> If you changed it, what advantages are there to your approach?

We kept the identity mapping (tid == pid).

**Advantages of identity mapping:**
1. **Simplicity**: No need for translation table or mapping logic
2. **Efficiency**: No overhead in looking up pid from tid
3. **Consistency**: Thread and process IDs match, simplifying debugging

**Potential advantages of separate mapping:**
1. **Security**: Could hide internal thread IDs from user programs
2. **Flexibility**: Could reuse PIDs without reusing TIDs
3. **Compatibility**: Could make PIDs sequential/predictable while TIDs are random

**For Pintos:**
Identity mapping is appropriate because:
- One-to-one relationship between threads and processes (no kernel threads)
- No security requirements for hiding implementation details
- Simplicity is more valuable than theoretical flexibility

			   SURVEY QUESTIONS
			   ================

>> In your opinion, was this assignment, or any one of the three problems
>> in it, too easy or too hard?  Did it take too long or too little time?

The assignment was challenging but fair. Argument passing was straightforward, but system calls and process management required careful thought about race conditions and resource management. The debugging process was time-consuming due to the difficulty of adding print statements in kernel code.

>> Did you find that working on a particular part of the assignment gave
>> you greater insight into some aspect of OS design?

Yes, implementing process synchronization (exec/wait) gave deep insight into:
- Why parent-child relationships need persistent data structures
- How semaphores solve race conditions elegantly
- The complexity of resource cleanup when processes exit unexpectedly

The pointer validation also illustrated the kernel's responsibility to protect itself from malicious user programs.

>> Is there some particular fact or hint we should give students in
>> future quarters to help them solve the problems?  Conversely, did you
>> find any of our guidance to be misleading?

**Helpful hints for future students:**
1. Start with a simple approach (validate-before-access) rather than complex page fault handling
2. The child_status structure needs to be heap-allocated, not part of thread struct
3. String validation must check across page boundaries, not just within one page
4. Test frequently with individual test cases, not just full suite

**Potentially misleading:**
The inline assembly examples for get_user/put_user are complex. Simpler validation-based approach should be presented as a valid alternative.

>> Do you have any suggestions for the TAs to more effectively assist
>> students, either for future quarters or the remaining projects?

1. Provide more intermediate checkpoints - e.g., "argument passing tests passing" before moving to syscalls
2. Offer debugging tips specific to Pintos (using GDB with QEMU, interpreting kernel panics)
3. Clarify that 100% test pass rate is achievable with clean design

>> Any other comments?

This project effectively teaches OS fundamentals. The test suite is comprehensive and helpful. The gradual progression from simple (halt, exit) to complex (exec, wait) syscalls helps build understanding incrementally.
