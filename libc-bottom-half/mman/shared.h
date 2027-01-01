#ifdef __wasip1__
static void release_allocation(struct allocation *a) {
  free(a->shadow);
  free(a->base);
  free(a);
}

static void complete_change(void) {
  STRONG_LOCK(mappings_lock);
  end_change_locked();
  STRONG_UNLOCK(mappings_lock);
}

#ifdef _REENTRANT
// Another thread is changing this copy, and libc knows of no claim to wait for.
// That can last as long as the host loads or saves a file. Most changes end with
// a wake, but a first mmap does not, so the pause has an end.
static void pause_before_query(void) {
  const struct timespec pause = {.tv_nsec = 1000000};
  __wasilibc_futex_wait(&releases, releases, CLOCK_MONOTONIC, &pause, 0);
}
#else
static void pause_before_query(void) {}
#endif

// Callers name a page by its address, which all requests for it share. So
// these requests agree on its protection, and it stays writable as long as any
// of them may store there.
static unsigned char *live_page(struct map *map, uintptr_t addr) {
  if (!contains(map, addr, 1))
    return NULL;
  unsigned char *page = map->pages + page_index(map, addr);
  return *page == GONE ? NULL : page;
}

static void agree(struct map *map, struct map *alias) {
  for (size_t i = 0; i < map->rounded_len / PAGESIZE; i++) {
    unsigned char *page = live_page(alias, (uintptr_t)map->addr + i * PAGESIZE);
    if (page && *page != map->pages[i])
      *page = map->pages[i] = WRITABLE;
  }
}

// Give the pages from `first` on their state.
static void add_pages_locked(struct map *map, size_t first,
                             enum page_state state) {
  memset(map->pages + first, state, map->rounded_len / PAGESIZE - first);
  for (struct map *m = mappings; m; m = m->next)
    if (m != map && m->copy == map->copy)
      agree(map, m);
}

static bool shared_page_locked(const struct allocation *a, uintptr_t addr) {
  unsigned requests = 0;
  for (struct map *m = mappings; m; m = m->next)
    requests += m->copy == a && live_page(m, addr);
  return requests > 1;
}

static bool in_range(uintptr_t addr, uintptr_t begin, size_t length) {
  return addr >= begin && addr - begin < length;
}

// A page that a downgrade of this range leaves writable. With several requests
// for a page, the caller can be one that never stored there.
static bool keeps_writer_locked(const struct map *map, uintptr_t begin,
                                size_t length) {
  for (size_t i = 0; i < map->rounded_len / PAGESIZE; i++) {
    uintptr_t addr = (uintptr_t)map->addr + i * PAGESIZE;
    if (map->pages[i] != WRITABLE)
      continue;
    if (!in_range(addr, begin, length) || shared_page_locked(map->copy, addr))
      return true;
  }
  return false;
}

static bool writer_left_locked(const struct allocation *a, uintptr_t begin,
                               size_t length) {
  for (struct map *m = mappings; m; m = m->next)
    if (m->copy == a && keeps_writer_locked(m, begin, length))
      return true;
  return false;
}

static void record_protection_locked(struct map *map, uintptr_t begin,
                                     size_t length, int prot) {
  for (size_t i = 0; i < map->rounded_len / PAGESIZE; i++) {
    uintptr_t addr = (uintptr_t)map->addr + i * PAGESIZE;
    if (map->pages[i] == GONE || !in_range(addr, begin, length))
      continue;
    if (prot & PROT_WRITE)
      map->pages[i] = WRITABLE;
    else if (!shared_page_locked(map->copy, addr))
      map->pages[i] = READABLE;
  }
}

// The host still keeps every part of the original request at its address, so
// pages within it can go and come back without a call.
static void resize_in_place_locked(struct map *map, size_t length) {
  size_t before = map->rounded_len / PAGESIZE;
  map->rounded_len = map->live = length;
  if (length / PAGESIZE > before)
    add_pages_locked(map, before, map->pages[before - 1]);
}

static bool several_requests_locked(const struct allocation *a) {
  unsigned requests = 0;
  for (struct map *m = mappings; m; m = m->next)
    requests += m->copy == a;
  return requests > 1;
}

// Map and Remap install a new request. Protect changes the existing copy.
// The source, if any, is claimed until the caller finishes publishing.
struct change {
  uint32_t op;
  int fd;
  off_t offset;
  size_t length;
  int prot;
  struct map *old;
  bool may_move;
  // The host has answered this request before.
  bool asked;
  // An existing copy that this change also claims.
  struct allocation *target;
  // Somebody else claims the target. The caller releases the source, waits
  // for the copy at this base and starts again.
  void *blocked;
};

static int mapping_call(const struct change *c, void *copy, void *twin,
                        size_t capacity, __waffle_mapping_t *out) {
  return __waffle_mmap_shared_hook(
      c->op, c->fd, c->offset, c->length, c->prot, c->old ? c->old->addr : NULL,
      c->old ? c->old->extent : 0, copy, twin, capacity, out);
}

static void release_target_locked(struct change *c) {
  if (c->target)
    release_locked(c->target);
  c->target = NULL;
}

// A query reserves nothing. By the time its answer is here, another thread can
// have unmapped the copy and got its address for another file. Only an answer
// that names a copy claimed before the query is good. For any other copy,
// claim it and return EAGAIN to query again.
static int hold_target_locked(struct change *c,
                              const __waffle_mapping_t *plan) {
  struct allocation *held = c->old ? c->old->copy : NULL;
  if (held && held->base == plan->base)
    return 0;
  held = c->target;
  if (held && held->base == plan->base && held->bytes == plan->bytes &&
      held->shadow == plan->shadow)
    return 0;
  release_target_locked(c);
  if (!plan->base)
    return 0;
  struct allocation *a = *allocation_link(plan->base);
  // The thread that made this copy has not recorded it yet.
  if (!a) {
    STRONG_UNLOCK(mappings_lock);
    pause_before_query();
    STRONG_LOCK(mappings_lock);
    return EAGAIN;
  }
  if (!a->busy) {
    a->busy = true;
    c->target = a;
    return EAGAIN;
  }
  if (c->old) {
    c->blocked = plan->base;
    return EBUSY;
  }
  await_locked(plan->base);
  return EAGAIN;
}

static int commit_change(struct change *c, __waffle_mapping_t plan,
                         __waffle_mapping_t *out) {
  void *copy = NULL, *twin = NULL;
  int error = 0;
  if (!plan.base)
    error = posix_memalign(&copy, PAGESIZE, plan.bytes);
  if (!error && (c->prot & PROT_WRITE) && !plan.shadow)
    error = posix_memalign(&twin, PAGESIZE, plan.bytes);
  if (!error)
    error = mapping_call(c, copy ? copy : plan.base, twin ? twin : plan.shadow,
                         plan.bytes, out);
  // Two first-time queries may race. The reply names the winning proposal.
  if (error || out->base != copy)
    free(copy);
  if (error || out->shadow != twin)
    free(twin);
  return error;
}

static bool must_move(const struct change *c, const __waffle_mapping_t *plan) {
  return !plan->base ||
         (uintptr_t)plan->base + plan->bias != (uintptr_t)c->old->addr;
}

// The host shares no memory with this program, or not this file. A host without
// the call shares nothing. Only the first answer to an mmap can say that. After
// any other answer it is a real error.
static bool shares_nothing(const struct change *c, int error) {
  return c->op == __WAFFLE_MAP && !c->asked &&
         (error == ENOTSUP || error == ENOSYS);
}

// The caller releases the target, also after an error. The result is negative
// if the host shares nothing.
static int negotiate(struct change *c, __waffle_mapping_t *out) {
  int error;
  bool refused = false;
  do {
    __waffle_mapping_t plan;
    error = mapping_call(c, NULL, NULL, 0, &plan);
    if (shares_nothing(c, error))
      return -error;
    c->asked = true;
    if (error == EAGAIN)
      pause_before_query();
    if (error)
      continue;
    if (c->op == __WAFFLE_REMAP && !c->may_move && must_move(c, &plan))
      return ENOMEM;
    STRONG_LOCK(mappings_lock);
    error = hold_target_locked(c, &plan);
    STRONG_UNLOCK(mappings_lock);
    if (error) {
      refused = false;
      continue;
    }
    // The answer still names the copy that the host refused.
    if (refused && c->target)
      return EINVAL;
    error = commit_change(c, plan, out);
    // A Map finds its file and its right to write by the descriptor, each time
    // anew. Another thread can change either after the query. The claimed copy
    // is then in the way of the new mapping, which the host calls EINVAL.
    refused = error == EINVAL && c->op == __WAFFLE_MAP && c->target;
    if (refused)
      error = EAGAIN;
  } while (error == EAGAIN);
  return error;
}

// A racing duplicate can finish first. Keep a single owner per base even
// while the last local request goes away and another is being published.
static void install_locked(struct map *map, struct allocation **spare,
                           const __waffle_mapping_t *out,
                           const struct change *c) {
  struct allocation **link = allocation_link(out->base);
  if (!*link) {
    *link = *spare;
    *spare = NULL;
    **link = (struct allocation){.base = out->base, .bytes = out->bytes};
  }
  map->copy = *link;
  if (!c->old || c->old->copy != map->copy)
    map->copy->references++;
  if (out->shadow)
    map->copy->shadow = out->shadow;
  // Mapping a reader onto an existing writer does not downgrade it.
  if (!map->copy->prot || (c->prot & PROT_WRITE))
    map->copy->prot = c->prot;
  map->addr = (char *)out->base + out->bias;

  size_t kept = c->old ? c->old->rounded_len / PAGESIZE : 0;
  enum page_state state = c->prot & PROT_WRITE ? WRITABLE : READABLE;
  if (kept) {
    memcpy(map->pages, c->old->pages, kept);
    state = map->pages[kept - 1];
  }
  add_pages_locked(map, kept, state);
  register_locked(map);
}

// On success the source is gone. On an error its owner still claims it.
static int map_or_remap(struct map *map, struct change *c, void **result) {
  struct allocation *spare = malloc(sizeof(*spare));
  if (!spare)
    return ENOMEM;
  __waffle_mapping_t out;
  int error = negotiate(c, &out);
  struct map *retired = error ? NULL : c->old;
  STRONG_LOCK(mappings_lock);
  if (!error) {
    install_locked(map, &spare, &out, c);
    *result = map->addr;
  }
  release_target_locked(c);
  if (retired && retired->copy != map->copy)
    retired->copy->references--;
  if (retired)
    retire_locked(retired, out.released);
  STRONG_UNLOCK(mappings_lock);
  if (retired && out.released)
    release_allocation(retired->copy);
  free(retired);
  free(spare);
  return error;
}

// A negative result is the error of a host that shares nothing.
static int map_shared(struct map *map, int fd, off_t offset, int prot,
                      void **result) {
  if (!__waffle_mmap_shared_hook)
    return -ENOTSUP;
  struct change c = {.op = __WAFFLE_MAP,
                     .fd = fd,
                     .offset = offset,
                     .length = map->rounded_len,
                     .prot = prot};
  if (!(map->flags & MAP_ANON))
    return map_or_remap(map, &c, result);

  // Memory of its own needs no file, so ask before making one.
  c.fd = -1;
  c.offset = 0;
  __waffle_mapping_t out;
  int error = mapping_call(&c, NULL, NULL, 0, &out);
  if (shares_nothing(&c, error))
    return -error;
  c.asked = true;
  c.fd = memfd_create("mmap", MFD_CLOEXEC);
  if (c.fd < 0)
    return errno;
  error = ftruncate(c.fd, c.length) ? errno : map_or_remap(map, &c, result);
  // Even a close error cannot undo a committed mapping.
  (void)__close_nocancel(c.fd);
  return error;
}

static int change_protection(struct map *map, int prot) {
  struct change c = {.op = __WAFFLE_PROTECT,
                     .fd = -1,
                     .old = map,
                     .length = map->extent,
                     .prot = prot};
  __waffle_mapping_t out;
  int error = negotiate(&c, &out);
  STRONG_LOCK(mappings_lock);
  release_target_locked(&c);
  if (!error) {
    map->copy->prot = prot;
    if (out.shadow)
      map->copy->shadow = out.shadow;
  }
  STRONG_UNLOCK(mappings_lock);
  return error;
}

// The host protects a whole copy. A copy that is only for reading stops
// publishing its bytes, so ask for that when no page is left for writing.
static int protect_shared(struct map *map, uintptr_t begin, size_t length,
                          int prot) {
  struct allocation *a = map->copy;
  STRONG_LOCK(mappings_lock);
  bool write = (prot & PROT_WRITE) || writer_left_locked(a, begin, length);
  STRONG_UNLOCK(mappings_lock);
  if (write != !!(a->prot & PROT_WRITE)) {
    int error = change_protection(map, prot);
    if (error)
      return error;
  }
  STRONG_LOCK(mappings_lock);
  for (struct map *m = mappings; m; m = m->next)
    if (m->copy == a)
      record_protection_locked(m, begin, length, prot);
  STRONG_UNLOCK(mappings_lock);
  return 0;
}

static int finish_shared(struct map *map, uint32_t op, bool *released) {
  struct change c = {.op = op, .fd = -1, .old = map};
  __waffle_mapping_t out;
  int error = mapping_call(&c, NULL, NULL, 0, &out);
  if (!error && released)
    *released = out.released;
  return error;
}
#endif
