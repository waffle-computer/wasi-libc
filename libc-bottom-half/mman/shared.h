#ifdef __wasip1__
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
  struct allocation *borrowed;
};

static int mapping_call(const struct change *c, void *copy, void *twin,
                        size_t capacity, __waffle_mapping_t *out) {
  return __waffle_mmap_shared_hook(
      c->op, c->fd, c->offset, c->length, c->prot, c->old ? c->old->addr : NULL,
      c->old ? c->old->rounded_len : 0, copy, twin, capacity, out);
}

// A query reserves nothing. Don't lend the host a pointer that another
// thread has since unmapped, or let it go away during the second call.
static int borrow_locked(struct change *c, const __waffle_mapping_t *plan) {
  if (!plan->base)
    return 0;
  struct allocation *a = *allocation_link(plan->base);
  if (!a || a->bytes != plan->bytes || a->shadow != plan->shadow)
    return EAGAIN;
  if (c->old && c->old->copy == a)
    return 0;
  if (a->busy)
    return EBUSY;
  a->borrowers++;
  c->borrowed = a;
  return 0;
}

static void return_locked(struct change *c) {
  if (!c->borrowed)
    return;
  c->borrowed->borrowers--;
  c->borrowed = NULL;
}

static int commit_change(struct change *c, __waffle_mapping_t plan,
                         __waffle_mapping_t *out) {
  if (c->op == __WAFFLE_REMAP && !c->may_move &&
      (!plan.base ||
       (uintptr_t)plan.base + plan.bias != (uintptr_t)c->old->addr))
    return ENOMEM;

  STRONG_LOCK(mappings_lock);
  int error = borrow_locked(c, &plan);
  STRONG_UNLOCK(mappings_lock);
  if (error)
    return error;

  void *copy = NULL, *twin = NULL;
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
  if (error && c->borrowed) {
    STRONG_LOCK(mappings_lock);
    return_locked(c);
    STRONG_UNLOCK(mappings_lock);
  }
  return error;
}

static int negotiate(struct change *c, __waffle_mapping_t *out) {
  for (;;) {
    __waffle_mapping_t plan;
    int error = mapping_call(c, NULL, NULL, 0, &plan);
    if (!error)
      error = commit_change(c, plan, out);
    if (error != EAGAIN)
      return error;
  }
}

// A racing duplicate can finish first. Keep a single owner per base even
// while the last local request goes away and another is being published.
static void install_locked(struct map *map, struct allocation **spare,
                           const __waffle_mapping_t *out, int prot) {
  struct allocation **link = allocation_link(out->base);
  if (!*link) {
    *link = *spare;
    *spare = NULL;
    **link = (struct allocation){.base = out->base, .bytes = out->bytes};
  }
  map->copy = *link;
  if (out->shadow)
    map->copy->shadow = out->shadow;
  // Mapping a reader onto an existing writer does not downgrade it.
  if (!map->copy->prot || (prot & PROT_WRITE))
    map->copy->prot = prot;
  map->addr = (char *)out->base + out->bias;
  register_locked(map);
}

static int map_or_remap(struct map *map, struct change *c, void **result) {
  struct allocation *spare = malloc(sizeof(*spare));
  if (!spare)
    return ENOMEM;
  __waffle_mapping_t out;
  int error = negotiate(c, &out);
  if (!error) {
    STRONG_LOCK(mappings_lock);
    install_locked(map, &spare, &out, c->prot);
    return_locked(c);
    *result = map->addr;
    if (c->old)
      retire_locked(c->old, out.released);
    STRONG_UNLOCK(mappings_lock);
    if (c->old && out.released)
      release_allocation(c->old->copy);
  }
  free(spare);
  return error;
}

static int map_shared(struct map *map, int fd, off_t offset, int prot,
                      void **result) {
  if (!__waffle_mmap_shared_hook)
    return ENOTSUP;
  struct change c = {.op = __WAFFLE_MAP,
                     .fd = fd,
                     .offset = offset,
                     .length = map->rounded_len,
                     .prot = prot};
  if (!(map->flags & MAP_ANON))
    return map_or_remap(map, &c, result);

  c.fd = memfd_create("mmap", MFD_CLOEXEC);
  if (c.fd < 0)
    return errno;
  c.offset = 0;
  int error = ftruncate(c.fd, c.length) ? errno : map_or_remap(map, &c, result);
  // Even a close error cannot undo a committed mapping.
  (void)__close_nocancel(c.fd);
  return error;
}

static int protect_shared(struct map *map, int prot) {
  struct change c = {.op = __WAFFLE_PROTECT,
                     .fd = -1,
                     .old = map,
                     .length = map->rounded_len,
                     .prot = prot};
  __waffle_mapping_t out;
  int error = negotiate(&c, &out);
  if (error)
    return error;
  STRONG_LOCK(mappings_lock);
  map->copy->prot = prot;
  if (out.shadow)
    map->copy->shadow = out.shadow;
  return_locked(&c);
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
