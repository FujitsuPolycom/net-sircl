/* Relay admission uses the complete validated topology, independent of device discovery. */
#include "net_sircl_plan.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ROUTE_MODEL_HOSTS 8

struct canon_cable {
  int a, pa, b, pb;
};

static int cmp_canon_cable(const void *lhs, const void *rhs) {
  const struct canon_cable *x = lhs, *y = rhs;
  if (x->a != y->a) return x->a < y->a ? -1 : 1;
  if (x->pa != y->pa) return x->pa < y->pa ? -1 : 1;
  if (x->b != y->b) return x->b < y->b ? -1 : 1;
  if (x->pb != y->pb) return x->pb < y->pb ? -1 : 1;
  return 0;
}

static uint64_t fnv_u32(uint64_t h, uint32_t v) {
  for (int i = 0; i < 4; ++i)
    h = (h ^ ((v >> (i * 8)) & 0xffu)) * UINT64_C(1099511628211);
  return h;
}

static uint64_t fnv_str(uint64_t h, const char *s) {
  for (const unsigned char *p = (const unsigned char *)s; ; ++p) {
    h = (h ^ *p) * UINT64_C(1099511628211);
    if (!*p) break;
  }
  return h;
}

/* Hash canonical topology semantics (host order, sorted/oriented cables, port functions,
 * effective relay budget, and wire version) rather than raw struct bytes or padding. */
static uint64_t canonical_policy_hash(const struct sircl_core_topology *t, uint32_t budget, unsigned wire) {
  uint64_t h = UINT64_C(14695981039346656037);
  h = fnv_u32(h, (uint32_t)t->nhosts);
  for (int i = 0; i < t->nhosts; ++i) h = fnv_str(h, t->host[i]);
  struct canon_cable cables[2 * MAX_POSITIONS];
  int nc = t->ncables;
  if (nc < 0) nc = 0;
  if (nc > 2 * MAX_POSITIONS) nc = 2 * MAX_POSITIONS;
  for (int i = 0; i < nc; ++i) {
    int a = t->cable[i].a, pa = t->cable[i].pa, b = t->cable[i].b, pb = t->cable[i].pb;
    if (b < a || (b == a && pb < pa)) {
      int ta = a, tpa = pa;
      a = b; pa = pb; b = ta; pb = tpa;
    }
    cables[i] = (struct canon_cable){a, pa, b, pb};
  }
  qsort(cables, (size_t)nc, sizeof cables[0], cmp_canon_cable);
  h = fnv_u32(h, (uint32_t)nc);
  for (int i = 0; i < nc; ++i) {
    h = fnv_u32(h, (uint32_t)cables[i].a);
    h = fnv_u32(h, (uint32_t)cables[i].pa);
    h = fnv_u32(h, (uint32_t)cables[i].b);
    h = fnv_u32(h, (uint32_t)cables[i].pb);
  }
  for (int p = 0; p < 2; ++p)
    for (int l = 0; l < SIRCL_CORE_MAX_LANES; ++l)
      h = fnv_str(h, t->fn[p][l]);
  h = fnv_u32(h, budget);
  h = fnv_u32(h, (uint32_t)wire);
  return h;
}

int sircl_route_function(const struct sircl_core_topology *t, const char *name) {
  if (!name || !*name) return -1;
  for (int f = 0; f < ROUTE_FUNCTIONS; ++f)
    if (t->fn[f / 2][f % 2][0] && !strcmp(t->fn[f / 2][f % 2], name)) return f;
  return -1;
}

/* Return 1 only when every forward/reverse lane can be reconstructed exactly.
 * Otherwise retain the aggregate bound, including for larger topologies. */
int sircl_route_allowances(const struct sircl_core_topology *t, uint32_t budget,
                            uint32_t caps[MAX_POSITIONS][ROUTE_FUNCTIONS]) {
  unsigned sources = t->nhosts > 2 ? (unsigned)t->nhosts - 2 : 1;
  uint32_t fallback = budget / sources / 64u * 64u;
  for (int s = 0; s < t->nhosts; ++s)
    for (int f = 0; f < ROUTE_FUNCTIONS; ++f) caps[s][f] = fallback;
  if (t->nhosts < 2 || t->nhosts > ROUTE_MODEL_HOSTS) return 0;
  int nlanes = t->fn[0][1][0] ? 2 : 1;
  if ((t->fn[1][1][0] != 0) != (nlanes == 2)) return 0;
  for (int f = 0; f < ROUTE_FUNCTIONS; ++f) {
    if (!t->fn[f / 2][f % 2][0]) continue;
    for (int h = 0; h < f; ++h)
      if (t->fn[h / 2][h % 2][0] && !strcmp(t->fn[f / 2][f % 2], t->fn[h / 2][h % 2])) return 0;
  }

  int neighbor[ROUTE_MODEL_HOSTS][2], arrival[ROUTE_MODEL_HOSTS][2];
  memset(neighbor, -1, sizeof neighbor);
  memset(arrival, -1, sizeof arrival);
  for (int c = 0; c < t->ncables; ++c) {
    int a = t->cable[c].a, b = t->cable[c].b, pa = t->cable[c].pa, pb = t->cable[c].pb;
    if (a < 0 || b < 0 || a >= t->nhosts || b >= t->nhosts || a == b ||
        pa < 0 || pa > 1 || pb < 0 || pb > 1 || neighbor[a][pa] >= 0 || neighbor[b][pb] >= 0) return 0;
    neighbor[a][pa] = b; arrival[a][pa] = pb;
    neighbor[b][pb] = a; arrival[b][pb] = pa;
  }
  /* A queue is (relay, outgoing port, function class). A source allowance is
   * (origin, first port, function class); multiple destinations/QPs share it. */
  uint32_t users[ROUTE_MODEL_HOSTS * ROUTE_FUNCTIONS] = {0};
  unsigned weight[ROUTE_MODEL_HOSTS * ROUTE_FUNCTIONS] = {0};
  for (int s = 0; s < t->nhosts; ++s)
    for (int d = 0; d < t->nhosts; ++d) if (d != s) {
      const char *fn[2], *back[2];
      int relays, reverse_relays;
      int nl = sircl_core_topology_route(t, s, d, fn, &relays);
      if (nl < 0) continue;
      if (nl != nlanes || sircl_core_topology_route(t, d, s, back, &reverse_relays) != nl || reverse_relays != relays)
        return 0;
      for (int lane = 0; lane < nl; ++lane) {
        int f = sircl_route_function(t, fn[lane]);
        if (f < 0) return 0;
        int origin = s * ROUTE_FUNCTIONS + f, u = s, port = f / 2;
        weight[origin] += (unsigned)relays;
        for (int hop = 0; ; ++hop) {
          if (hop > relays || neighbor[u][port] < 0) return 0;
          int v = neighbor[u][port], in = arrival[u][port];
          if (v == d) {
            if (hop != relays || strcmp(back[lane], t->fn[in][f % 2])) return 0;
            break;
          }
          port = 1 - in; u = v;
          users[u * ROUTE_FUNCTIONS + port * 2 + f % 2] |= UINT32_C(1) << origin;
        }
      }
    }
  uint32_t result[ROUTE_MODEL_HOSTS * ROUTE_FUNCTIONS];
  for (int a = 0; a < t->nhosts * ROUTE_FUNCTIONS; ++a) result[a] = budget / 64u * 64u;
  for (int q = 0; q < t->nhosts * ROUTE_FUNCTIONS; ++q) {
    unsigned total = 0;
    for (int a = 0; a < t->nhosts * ROUTE_FUNCTIONS; ++a)
      if (users[q] & (UINT32_C(1) << a)) total += weight[a];
    for (int a = 0; a < t->nhosts * ROUTE_FUNCTIONS; ++a) if (users[q] & (UINT32_C(1) << a)) {
      uint32_t share = (uint32_t)((uint64_t)budget * weight[a] / total / 64u * 64u);
      if (share < result[a]) result[a] = share;
    }
  }
  /* Preserve enough room for a 640-byte control pair and independent progress. */
  for (int a = 0; a < t->nhosts * ROUTE_FUNCTIONS; ++a)
    if (weight[a] && result[a] < 1024) return 0;
  for (int s = 0; s < t->nhosts; ++s)
    for (int f = 0; f < ROUTE_FUNCTIONS; ++f) caps[s][f] = result[s * ROUTE_FUNCTIONS + f];
  return 1;
}
/* Split the existing physical envelope 7B/5 into forward charge 6B/5 and
 * reverse ACK debt B/5. Both use the SAME source weights. Rounding only lowers
 * allowances. Tiny shares retain the aggregate policy for the whole topology:
 * every admitted source must be able to reserve a two-packet control pair. */
int sircl_split_allowances(const struct sircl_core_topology *t, int derived,
                            uint32_t caps[MAX_POSITIONS][ROUTE_FUNCTIONS],
                            uint32_t ack[MAX_POSITIONS][ROUTE_FUNCTIONS]) {
  memset(ack, 0, MAX_POSITIONS * ROUTE_FUNCTIONS * sizeof(uint32_t));
  if (!derived) return 0;
  for (int s = 0; s < t->nhosts; ++s)
    for (int f = 0; f < ROUTE_FUNCTIONS; ++f)
      if (t->fn[f / 2][f % 2][0] && caps[s][f] < 1280) return 0;
  for (int s = 0; s < t->nhosts; ++s)
    for (int f = 0; f < ROUTE_FUNCTIONS; ++f) {
      if (!t->fn[f / 2][f % 2][0]) continue;
      ack[s][f] = caps[s][f] / 5u / 128u * 128u;
      caps[s][f] = caps[s][f] * 6u / 5u / 64u * 64u;
    }
  return 1;
}

int sircl_route_plan_load(const char *path, uint32_t budget, unsigned wire,
                          struct sircl_route_plan *plan, char *error, size_t len) {
  memset(plan, 0, sizeof *plan);
  struct sircl_core_topology *t = &plan->topology;
  if (sircl_core_topology_parse(path, t, error, len)) return -1;
  if (t->budget < 65536 || t->budget > 393216 || budget < 65536 || budget > 327680) {
    snprintf(error, len, "relay_budget must be 65536..393216; effective budget ceiling 65536..327680");
    return -1;
  }
  plan->budget = t->budget < budget ? t->budget : budget;
  t->budget = plan->budget;
  plan->derived = sircl_route_allowances(t, plan->budget, plan->caps);
  sircl_split_allowances(t, plan->derived, plan->caps, plan->acks);
  plan->policy = canonical_policy_hash(t, plan->budget, wire);
  return 0;
}
