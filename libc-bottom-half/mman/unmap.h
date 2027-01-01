#ifdef __wasip1__
// Several requests can hold the same page, and nothing in a call tells which
// of them is meant. So one munmap takes one request off each page in its range,
// whichever that is. A page goes only with its last request.

// The copy that this range lies in, once nobody claims it.
static struct allocation *idle_copy_locked(uintptr_t begin, size_t length) {
  struct allocation *a = allocations;
  while (a) {
    uintptr_t base = (uintptr_t)a->base;
    if (begin < base || length > a->bytes || begin - base > a->bytes - length) {
      a = a->next;
      continue;
    }
    if (!a->busy)
      return a;
    await_locked(a->base);
    a = allocations;
  }
  return NULL;
}

static size_t live_bytes(const struct map *map, uintptr_t addr, size_t length) {
  if (map->live == map->rounded_len)
    return length;
  size_t first = page_index(map, addr);
  size_t bytes = 0;
  for (size_t i = 0; i < length / PAGESIZE; i++)
    if (map->pages[first + i] != GONE)
      bytes += PAGESIZE;
  return bytes;
}

static bool holds_range(const struct map *map, uintptr_t begin, size_t length) {
  return contains(map, begin, length) &&
         live_bytes(map, begin, length) == length;
}

// Prefer the request with just this range, and then one with little left. The
// others stay whole, as mremap needs them.
static struct map *range_holder_locked(const struct allocation *a,
                                       uintptr_t begin, size_t length) {
  struct map *best = NULL;
  for (struct map *m = mappings; m; m = m->next) {
    if (m->copy != a || !holds_range(m, begin, length))
      continue;
    if ((uintptr_t)m->addr == begin && m->rounded_len == length)
      return m;
    if (!best || m->live < best->live)
      best = m;
  }
  return best;
}

static struct map *page_holder_locked(const struct allocation *a,
                                      uintptr_t addr) {
  struct map *best = NULL;
  for (struct map *m = mappings; m; m = m->next)
    if (m->copy == a && live_page(m, addr) && (!best || m->live < best->live))
      best = m;
  return best;
}

// Count what each request loses. take_pages_locked repeats these choices, as
// `live` stays the same until then and the claim keeps everybody else away.
static size_t count_taken_locked(const struct allocation *a, uintptr_t begin,
                                 size_t length, struct map *holder) {
  for (struct map *m = mappings; m; m = m->next)
    if (m->copy == a)
      m->taken = 0;
  if (holder)
    return holder->taken = length;
  size_t taken = 0;
  for (size_t i = 0; i < length; i += PAGESIZE) {
    struct map *map = page_holder_locked(a, begin + i);
    if (!map)
      continue;
    map->taken += PAGESIZE;
    taken += PAGESIZE;
  }
  return taken;
}

// Chain the requests that lose their last page, and count the others.
static unsigned find_finished_locked(const struct allocation *a,
                                     struct map **finished) {
  unsigned left = 0;
  for (struct map *m = mappings; m; m = m->next) {
    if (m->copy != a)
      continue;
    if (m->live > m->taken) {
      left++;
      continue;
    }
    m->batch_next = *finished;
    *finished = m;
  }
  return left;
}

// Any request of a copy can name it, because the host only counts them. After
// an error it has fewer references than libc has requests. All pages are still
// good, since at least one reference is left, and a later call drops it.
static int drop_references(struct allocation *a, struct map *finished,
                           unsigned left, bool *released) {
  int error = 0;
  for (; finished && a->references > left && !error;
       finished = finished->batch_next) {
    error = finish_shared(finished, __WAFFLE_UNMAP, released);
    if (!error)
      a->references--;
  }
  return error;
}

static void take_pages_locked(const struct allocation *a, uintptr_t begin,
                              size_t length, struct map *holder) {
  for (size_t i = 0; i < length; i += PAGESIZE) {
    struct map *map = holder ? holder : page_holder_locked(a, begin + i);
    if (map)
      *live_page(map, begin + i) = GONE;
  }
  struct map **link = &mappings;
  while (*link) {
    struct map *m = *link;
    if (m->copy == a)
      m->live -= m->taken;
    if (m->copy == a && !m->live)
      *link = m->next;
    else
      link = &m->next;
  }
}

// All pages of the range go, or after an error none.
static int unmap_shared(uintptr_t begin, size_t length) {
  STRONG_LOCK(mappings_lock);
  struct allocation *a = idle_copy_locked(begin, length);
  struct map *holder = a ? range_holder_locked(a, begin, length) : NULL;
  if (!a || !count_taken_locked(a, begin, length, holder)) {
    STRONG_UNLOCK(mappings_lock);
    return EINVAL;
  }
  struct map *finished = NULL;
  unsigned left = find_finished_locked(a, &finished);
  a->busy = true;
  begin_change_locked();
  STRONG_UNLOCK(mappings_lock);

  bool released = false;
  int error = drop_references(a, finished, left, &released);

  STRONG_LOCK(mappings_lock);
  if (!error)
    take_pages_locked(a, begin, length, holder);
  if (released)
    *allocation_link(a->base) = a->next;
  release_locked(a);
  STRONG_UNLOCK(mappings_lock);
  while (!error && finished) {
    struct map *next = finished->batch_next;
    free(finished);
    finished = next;
  }
  if (released)
    release_allocation(a);
  complete_change();
  return error;
}
#endif
