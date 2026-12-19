#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <sys/stat.h>

Global OS_GFX_State *os_gfx_state = 0;

////////////////////////////////
//~ EINTR Retry Helper

#define POSIX_RETRY_ON_EINTR(expr)           \
(__extension__({                             \
__typeof__(expr) __ret;                      \
do {                                         \
  __ret = (expr);                            \
} while ((__ret == -1) && errno == EINTR);   \
__ret;                                       \
}))

////////////////////////////////
//~ File

Internal OS_File os_file_open(OS_Access_Flags flags, String8 path)
{
  Temp_Arena scratch = scratch_begin(0, 0);
  String8    name    = push_str8_copy(scratch.arena, path);
  I1         write   = (flags & (OS_ACCESS_FLAG__WRITE | OS_ACCESS_FLAG__APPEND)) != 0;
  SI1        mode    = write ? ((flags & OS_ACCESS_FLAG__READ) ? O_RDWR : O_WRONLY) : O_RDONLY;

  if (!(flags & OS_ACCESS_FLAG__INHERITED))
  {
    mode |= O_CLOEXEC;
  }

  if (write)
  {
    mode |= O_CREAT;
  }

  if (flags & OS_ACCESS_FLAG__CREATE_NEW)
  {
    mode |= O_CREAT | O_EXCL;
  }
  else if (write && !(flags & OS_ACCESS_FLAG__APPEND))
  {
    mode |= O_TRUNC;
  }

  if (flags & OS_ACCESS_FLAG__APPEND)
  {
    mode |= O_APPEND;
  }

  OS_File result = {.fd = POSIX_RETRY_ON_EINTR(open((CString)name.str, mode, 0666))};

  scratch_end(scratch);

  return result;
}

Internal void os_file_close(OS_File file)
{
  if (file.fd >= 0)
  {
    close(file.fd);
  }
}

Internal L1 os_file_io(OS_File file, L1 offset, void *data, L1 size, I1 write_mode)
{
  L1 result = 0;

  if (file.fd >= 0 && offset <= INT64_MAX && size <= INT64_MAX - offset)
  {
    while (result < size)
    {
      size_t   chunk = (size_t)Min(size - result, (L1)INT_MAX);
      B1      *ptr   = (B1 *)data + result;
      off_t    pos   = (off_t)(offset + result);
      ssize_t  count = write_mode ? pwrite(file.fd, ptr, chunk, pos) : pread(file.fd, ptr, chunk, pos);

      if (count > 0)
      {
        result += (L1)count;
      }
      else if (count == 0 || errno != EINTR)
      {
        break;
      }
    }
  }

  return result;
}

Internal L1 os_file_read(OS_File file, L1 offset, void *data, L1 size)
{
  return os_file_io(file, offset, data, size, 0);
}

Internal L1 os_file_write(OS_File file, L1 offset, String8 bytes)
{
  return os_file_io(file, offset, bytes.str, bytes.len, 1);
}

Internal OS_File_Properties os_file_properties_from_stat(struct stat *st)
{
  OS_File_Properties result = {0};

#if defined(__APPLE__)
  struct timespec modified = st->st_mtimespec;
#else
  struct timespec modified = st->st_mtim;
#endif

  result.size     = (L1)st->st_size;
  result.modified = (L1)modified.tv_sec * 1000000000 + (L1)modified.tv_nsec;

  if (S_ISDIR(st->st_mode))
  {
    result.flags |= OS_FILE_PROPERTY_FLAG__IS_FOLDER;
  }

  return result;
}

Internal OS_File_Properties os_properties_from_file(OS_File file)
{
  OS_File_Properties result = {0};
  struct stat        st;

  if (file.fd >= 0 && fstat(file.fd, &st) == 0)
  {
    result = os_file_properties_from_stat(&st);
  }

  return result;
}

Internal OS_File_Properties os_properties_from_file_path(String8 path)
{
  OS_File_Properties result  = {0};
  Temp_Arena         scratch = scratch_begin(0, 0);
  String8            name    = push_str8_copy(scratch.arena, path);
  struct stat        st;

  if (name.str && stat((CString)name.str, &st) == 0)
  {
    result = os_file_properties_from_stat(&st);
  }

  scratch_end(scratch);

  return result;
}

Internal String8 os_string_from_file_range(Arena *arena, OS_File file, L1 offset, L1 size)
{
  L1      pre_pos = arena_pos(arena);
  String8 result  = {0};

  result.str = push_array_no_zero(arena, B1, size);

  if (result.str)
  {
    result.len = os_file_read(file, offset, result.str, size);

    if (result.len == 0)
    {
      arena_pop_to(arena, pre_pos);

      result.str = 0;
    }
    else if (result.len < size)
    {
      // Give back what was not read. Pop relative to the data, not pre_pos: the push may have
      // added alignment padding in front of it.
      arena_pop_to(arena, (L1)(result.str - (B1 *)arena) + result.len);
    }
  }

  return result;
}

Internal String8 os_data_from_file_path(Arena *arena, String8 path)
{
  OS_File            file   = os_file_open(OS_ACCESS_FLAG__READ, path);
  OS_File_Properties props  = os_properties_from_file(file);
  String8            result = os_string_from_file_range(arena, file, 0, props.size);

  os_file_close(file);

  return result;
}

Internal I1 os_write_data_to_file_path(String8 path, String8 data)
{
  I1      result = 0;
  OS_File file   = os_file_open(OS_ACCESS_FLAG__WRITE, path);

  if (file.fd >= 0)
  {
    result = os_file_write(file, 0, data) == data.len;

    os_file_close(file);
  }

  return result;
}

Internal I1 os_write_data_list_to_file(OS_File file, String8_List list)
{
  Temp_Arena  scratch     = scratch_begin(0, 0);
  L1          buffer_size = Min(MiB(4), list.total_length);
  B1         *buffer      = 0;
  L1          used        = 0;
  L1          offset      = 0;
  I1          good        = file.fd >= 0;

  for (String8_Node *node = list.first; node != 0 && good; node = node->next)
  {
    String8 bytes = node->value;
    I1      big   = bytes.len >= buffer_size;

    if (bytes.len == 0)
    {
      continue;
    }

    // Flush the buffer when this string goes straight to the file or does not fit.
    if (used != 0 && (big || used + bytes.len > buffer_size))
    {
      good    = os_file_write(file, offset, (String8){buffer, used}) == used;
      offset += used;
      used    = 0;
    }

    if (good && big)
    {
      good    = os_file_write(file, offset, bytes) == bytes.len;
      offset += bytes.len;
    }
    else if (good)
    {
      if (buffer == 0)
      {
        buffer = push_array_no_zero(scratch.arena, B1, buffer_size);
        good   = buffer != 0;
      }

      if (good)
      {
        memcpy(buffer + used, bytes.str, bytes.len);
        used += bytes.len;
      }
    }
  }

  if (good && used != 0)
  {
    good = os_file_write(file, offset, (String8){buffer, used}) == used;
  }

  scratch_end(scratch);

  return good;
}

Internal I1 os_write_data_list_to_file_path(String8 path, String8_List list)
{
  I1      result = 0;
  OS_File file   = os_file_open(OS_ACCESS_FLAG__WRITE, path);

  if (file.fd >= 0)
  {
    result = os_write_data_list_to_file(file, list);

    os_file_close(file);
  }

  return result;
}

Internal I1 os_file_flush(OS_File file)
{
  return file.fd >= 0 && POSIX_RETRY_ON_EINTR(fsync(file.fd)) == 0;
}

Internal I1 os_delete_file_at_path(String8 path)
{
  Temp_Arena scratch = scratch_begin(0, 0);
  String8    name    = push_str8_copy(scratch.arena, path);
  I1         result  = name.str && remove((CString)name.str) == 0;

  scratch_end(scratch);

  return result;
}

// Moves src over dst. On POSIX this replaces dst atomically: anyone opening dst sees the whole
// old file or the whole new one.
Internal I1 os_replace_file_path(String8 dst, String8 src)
{
  Temp_Arena scratch = scratch_begin(0, 0);
  String8    to      = push_str8_copy(scratch.arena, dst);
  String8    from    = push_str8_copy(scratch.arena, src);
  I1         result  = to.str && from.str && rename((CString)from.str, (CString)to.str) == 0;

  scratch_end(scratch);

  return result;
}

Internal void *os_reserve(L1 size)
{
  void *result = mmap(0, size, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
  return result == MAP_FAILED ? 0 : result;
}

Internal I1 os_commit(void *ptr, L1 size)
{
  return mprotect(ptr, size, PROT_READ | PROT_WRITE) == 0;
}

Internal void os_decommit(void *ptr, L1 size)
{
  madvise(ptr, size, MADV_DONTNEED);
  mprotect(ptr, size, PROT_NONE);
}

Internal void os_memory_release(void *ptr, L1 size)
{
  munmap(ptr, size);
}

Internal I1 os_core_count(void)
{
  long count = sysconf(_SC_NPROCESSORS_ONLN);
  return count > 0 ? (I1)count : 1;
}

//~ kti: Thread

Internal OS_Thread os_thread_launch(ThreadFunc *func, void *ptr)
{
  OS_Thread result = {0};

  pthread_create(&result.handle, 0, func, ptr);

  return result;
}

Internal void os_thread_detach(OS_Thread thread)
{
  pthread_detach(thread.handle);
}

Internal void os_thread_join(OS_Thread thread)
{
  pthread_join(thread.handle, 0);
}

//~ kti: Sync

typedef struct OS_Sync_State OS_Sync_State;
struct OS_Sync_State
{
  Arena          *arena;
  pthread_mutex_t entity_mutex;
  OS_Mutex        first_free_mutex;
  OS_Cond_Var     first_free_cond_var;
};

Global OS_Sync_State  os_sync_state;
Global pthread_once_t os_sync_once = PTHREAD_ONCE_INIT;

Internal I1 os_cond_var_init_platform(OS_Cond_Var cond_var);
Internal I1 os_cond_var_wait_platform(OS_Cond_Var cond_var, OS_Mutex mutex, L1 endt);

Internal void os_sync_init(void)
{
  os_sync_state.arena = arena_alloc(MiB(4));

  pthread_mutex_init(&os_sync_state.entity_mutex, 0);
}

Internal void os_mutex_entity_release(OS_Mutex mutex)
{
  pthread_mutex_lock(&os_sync_state.entity_mutex);
  SLLStackPush(os_sync_state.first_free_mutex, mutex);
  pthread_mutex_unlock(&os_sync_state.entity_mutex);
}

Internal OS_Mutex os_mutex_alloc(void)
{
  pthread_once(&os_sync_once, os_sync_init);
  pthread_mutex_lock(&os_sync_state.entity_mutex);

  OS_Mutex mutex = os_sync_state.first_free_mutex;

  if (mutex != 0)
  {
    SLLStackPop(os_sync_state.first_free_mutex);
  }
  else
  {
    mutex = push_array(os_sync_state.arena, struct OS_Mutex, 1);
  }

  pthread_mutex_unlock(&os_sync_state.entity_mutex);

  mutex->next = 0;

  I1 init_result = pthread_mutex_init(&mutex->handle, 0);

  if (init_result != 0)
  {
    os_mutex_entity_release(mutex);

    mutex = 0;
  }

  return mutex;
}

Internal void os_mutex_release(OS_Mutex mutex)
{
  if (!MemoryIsZeroStruct(&mutex))
  {
    pthread_mutex_destroy(&mutex->handle);
    os_mutex_entity_release(mutex);
  }
}

Internal void os_mutex_take(OS_Mutex mutex)
{
  if (!MemoryIsZeroStruct(&mutex))
  {
    pthread_mutex_lock(&mutex->handle);
  }
}

Internal void os_mutex_drop(OS_Mutex mutex)
{
  if (!MemoryIsZeroStruct(&mutex))
  {
    pthread_mutex_unlock(&mutex->handle);
  }
}

Internal void os_cond_var_entity_release(OS_Cond_Var cond_var)
{
  pthread_mutex_lock(&os_sync_state.entity_mutex);
  SLLStackPush(os_sync_state.first_free_cond_var, cond_var);
  pthread_mutex_unlock(&os_sync_state.entity_mutex);
}

Internal OS_Cond_Var os_cond_var_alloc(void)
{
  pthread_once(&os_sync_once, os_sync_init);
  pthread_mutex_lock(&os_sync_state.entity_mutex);

  OS_Cond_Var cond_var = os_sync_state.first_free_cond_var;

  if (cond_var != 0)
  {
    SLLStackPop(os_sync_state.first_free_cond_var);
  }
  else
  {
    cond_var = push_array(os_sync_state.arena, struct OS_Cond_Var, 1);
  }

  pthread_mutex_unlock(&os_sync_state.entity_mutex);

  cond_var->next = 0;

  I1 init_result = os_cond_var_init_platform(cond_var);

  if (init_result != 0)
  {
    os_cond_var_entity_release(cond_var);

    cond_var = 0;
  }

  return cond_var;
}

Internal void os_cond_var_release(OS_Cond_Var cond_var)
{
  if (!MemoryIsZeroStruct(&cond_var))
  {
    pthread_cond_destroy(&cond_var->handle);
    os_cond_var_entity_release(cond_var);
  }
}

Internal I1 os_cond_var_wait(OS_Cond_Var cond_var, OS_Mutex mutex, L1 endt)
{
  I1 result = 0;

  if (   !MemoryIsZeroStruct(&cond_var)
      && !MemoryIsZeroStruct(&mutex))
  {
    os_cond_var_wait_platform(cond_var, mutex, endt);
  }

  return result;
}

Internal void os_cond_var_signal(OS_Cond_Var cond_var)
{
  if (!MemoryIsZeroStruct(&cond_var))
  {
    pthread_cond_signal(&cond_var->handle);
  }
}

Internal void os_cond_var_broadcast(OS_Cond_Var cond_var)
{
  if (!MemoryIsZeroStruct(&cond_var))
  {
    pthread_cond_broadcast(&cond_var->handle);
  }
}

Internal OS_Barrier os_barrier_alloc(I1 count)
{
  OS_Barrier result = {
    .mutex      = os_mutex_alloc(),
    .condition  = os_cond_var_alloc(),
    .threshold  = count,
    .count      = count,
  };
  return result;
}

Internal void os_barrier_release(OS_Barrier *barrier)
{
  os_cond_var_release(barrier->condition);
  os_mutex_release(barrier->mutex);
}

Internal void os_barrier_wait(OS_Barrier *barrier)
{
  if (barrier->threshold <= 1)
  {
    return;
  }

  I1  generation  =  atomic_load_I1(&barrier->generation);
  I1  remaining   =  __atomic_fetch_sub(&barrier->count, 1, __ATOMIC_ACQ_REL);

  if (remaining == 1)
  {
    // Arrival acquire/release operations collect every worker's writes. Publish
    // them through generation only after resetting the next round's count.
    os_mutex_take(barrier->mutex);
    __atomic_store_n(&barrier->count, barrier->threshold, __ATOMIC_RELAXED);
    __atomic_store_n(&barrier->generation, generation + 1, __ATOMIC_RELEASE);

    os_cond_var_broadcast(barrier->condition);
    os_mutex_drop(barrier->mutex);
  }
  else
  {
    // Short compute stages usually finish before parking would pay off. Bound
    // the spin so idle or descheduled workers do not keep other CPUs busy forever.
    for (I1 spin = 0; spin < 1024; spin += 1)
    {
      if (atomic_load_I1(&barrier->generation) != generation)
      {
        return;
      }
      Pause();
    }

    // Check and sleep under the publisher's mutex to avoid a missed wakeup.
    os_mutex_take(barrier->mutex);
    while (generation == atomic_load_I1(&barrier->generation))
    {
      os_cond_var_wait(barrier->condition, barrier->mutex, L1_MAX);
    }
    os_mutex_drop(barrier->mutex);
  }
}

Internal L1 os_clock(void)
{
  struct timespec ts = {0};

  clock_gettime(CLOCK_MONOTONIC, &ts);

  L1 result = (L1)ts.tv_sec * 1000000000LLU + (L1)ts.tv_nsec;

  return result;
}

Internal void os_sleep(L1 time)
{
  struct timespec ts = {
    .tv_sec   =  time / 1000000000LLU,
    .tv_nsec  =  time % 1000000000LLU,
  };

  nanosleep(&ts, 0);
}

Internal void *os_library_open(String8 filename)
{
  Temp_Arena  scratch        =  scratch_begin(0, 0);
  String8     cstr_filename  =  push_str8_copy(scratch.arena, filename);
  void        *handle        =  dlopen((CString)cstr_filename.str, RTLD_LAZY | RTLD_LOCAL);

  scratch_end(scratch);

  return handle;
}

Internal VoidProc *os_library_load_proc(void *lib, String8 name)
{
  Temp_Arena  scratch    =  scratch_begin(0, 0);
  String8     cstr_name  =  push_str8_copy(scratch.arena, name);
  VoidProc    *proc      =  dlsym(lib, (CString)cstr_name.str);

  scratch_end(scratch);

  return proc;
}

Internal void os_library_close(void *handle)
{
  if (handle != 0)
  {
    dlclose(handle);
  }
}
