/* Exercise initialization, actual RTS attributes and completion diagnostics over the CPU stand-in.
 * Link wrappers observe the provider boundary without changing the shared emulator. */
#include "../net_sircl.c"
#include <assert.h>
#include <sys/wait.h>

static struct ibv_qp_attr observed;
static int rts_calls, injected_status;
static char last_log[1024];

int __real_sccl_emu_ibv_modify_qp(struct ibv_qp *, struct ibv_qp_attr *, int);
int __wrap_sccl_emu_ibv_modify_qp(struct ibv_qp *qp, struct ibv_qp_attr *attr, int mask) {
  if ((mask & IBV_QP_STATE) && attr->qp_state == IBV_QPS_RTS) {
    assert((mask & (IBV_QP_TIMEOUT | IBV_QP_RETRY_CNT | IBV_QP_RNR_RETRY)) ==
           (IBV_QP_TIMEOUT | IBV_QP_RETRY_CNT | IBV_QP_RNR_RETRY));
    observed = *attr;
    ++rts_calls;
  }
  return __real_sccl_emu_ibv_modify_qp(qp, attr, mask);
}

int __real_sccl_emu_ibv_poll_cq(struct ibv_cq *, int, struct ibv_wc *);
int __wrap_sccl_emu_ibv_poll_cq(struct ibv_cq *cq, int count, struct ibv_wc *wc) {
  if (injected_status) {
    memset(wc, 0, sizeof *wc);
    wc->status = injected_status;
    injected_status = 0;
    return 1;
  }
  return __real_sccl_emu_ibv_poll_cq(cq, count, wc);
}

static void capture(ncclDebugLogLevel level, unsigned long flags, const char *file, int line,
                    const char *fmt, ...) {
  (void)level; (void)flags; (void)file; (void)line;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(last_log, sizeof last_log, fmt, ap);
  va_end(ap);
}

static void setting(const char *name, const char *value) {
  if (value) assert(!setenv(name, value, 1));
  else assert(!unsetenv(name));
}

static void check_qps(int timeout, int retry) {
  /* Both data senders and receive-side CTS senders enter RTS. */
  for (int position = 1; position <= 3; position += 2)
  for (int send = 0; send <= 1; ++send) {
    struct comm *c = comm_create(0, send);
    assert(c);
    struct net_sircl_meta peer;
    meta_fill(c, &peer);
    peer.position = position;
    int before = rts_calls;
    assert(comm_ready(c, &peer) == ncclSuccess);
    assert(rts_calls == before + 1);
    assert(observed.timeout == timeout && observed.retry_cnt == retry);
    assert(observed.rnr_retry == 7); /* RNR is independent of ACK retries. */
    injected_status = IBV_WC_RETRY_EXC_ERR;
    assert(drain(c) == ncclRemoteError);
    assert(strstr(last_log, "completion error 12"));
    assert(strstr(last_log, "NET_SIRCL_IB_TIMEOUT"));
    assert(strstr(last_log, position == 1 ? "position 1" : "position 3"));
    injected_status = IBV_WC_LOC_PROT_ERR;
    assert(drain(c) == ncclRemoteError);
    assert(!strstr(last_log, "raise NET_SIRCL_IB_TIMEOUT"));
    comm_destroy(c);
    g.relay_windows[0].error = ncclSuccess;
  }
}

static void valid(const char *timeout, const char *retry, int want_timeout, int want_retry) {
  setting("NET_SIRCL_IB_TIMEOUT", timeout);
  setting("NET_SIRCL_IB_RETRY_CNT", retry);
  void *ctx = NULL, *other = NULL;
  assert(sircl_init(&ctx, 0, NULL, capture, NULL) == ncclSuccess);
  char expected[80];
  snprintf(expected, sizeof expected, "IB timeout %d, retry count %d", want_timeout, want_retry);
  assert(strstr(last_log, expected));
  check_qps(want_timeout, want_retry);
  /* Live communicators share a snapshot; later environment edits cannot alter their QPs. */
  setting("NET_SIRCL_IB_TIMEOUT", "invalid");
  assert(sircl_init(&other, 0, NULL, capture, NULL) == ncclSuccess);
  assert(ctx && other && ctx != other);
  check_qps(want_timeout, want_retry);
  assert(sircl_finalize(other) == ncclSuccess);
  assert(sircl_finalize(other) == ncclInvalidArgument); /* duplicate finalize rejected */
  assert(sircl_finalize(NULL) == ncclInvalidArgument);  /* NULL finalize rejected */
  assert(g.refs == 1);
  assert(sircl_finalize(ctx) == ncclSuccess);
  assert(!g.refs && !g.ndevs);
}

static void check_channel_tuner(void) {
  const char *caps[] = {"NCCL_MAX_NCHANNELS", "NCCL_MIN_NCHANNELS", "NCCL_MAX_NRINGS",
                        "NCCL_MIN_NRINGS", "NCCL_MAX_CTAS", "NCCL_MIN_CTAS"};
  for (unsigned i = 0; i < 6; ++i) setting(caps[i], NULL);
  setting("NET_SIRCL_CHANNELS", NULL);
  void *ctx = NULL, *t = NULL;
  assert(sircl_init(&ctx, 0, NULL, capture, NULL) == ncclSuccess);
  int hosts = g.nhosts;
  for (int n = 2; n <= 8; ++n) {
    g.nhosts = n;
    assert(ncclTunerPlugin_v4.init(n, n, capture, &t) == ncclSuccess);
    float costs[7][3], original[7][3];
    for (int i = 0; i < 7; ++i) for (int j = 0; j < 3; ++j) costs[i][j] = i + j - 1.0f;
    memcpy(original, costs, sizeof costs);
    int channels = 0;
    assert(ncclTunerPlugin_v4.getCollInfo(t, ncclFuncAllReduce, 1<<26, 1,
                                        (float **)costs, 7, 3, 0, &channels) == ncclSuccess);
    assert(channels == (n == 2 ? 0 : 8));
    assert(!memcmp(costs, original, sizeof costs));
    assert(ncclTunerPlugin_v4.destroy(t) == ncclSuccess);
  }
  for (unsigned i = 0; i < 6; ++i) {
    setting(caps[i], i % 2 ? "" : "16");
    assert(tuner_init(4, 4, capture, &t) == ncclSuccess);
    assert(((struct sircl_tuning *)t)->channels == 0);
    tuner_destroy(t);
    setting(caps[i], NULL);
  }
  assert(tuner_init(4, 1, capture, &t) == ncclSuccess);
  assert(((struct sircl_tuning *)t)->channels == 0);
  tuner_destroy(t);
  setting("NET_SIRCL_CHANNELS", "16");
  assert(tuner_init(4, 4, capture, &t) == ncclSuccess);
  assert(((struct sircl_tuning *)t)->channels == 16);
  tuner_destroy(t);
  setting("NET_SIRCL_CHANNELS", "0");
  assert(tuner_init(4, 4, capture, &t) == ncclSuccess);
  assert(((struct sircl_tuning *)t)->channels == 0);
  tuner_destroy(t);
  setting("NET_SIRCL_CHANNELS", "65");
  assert(tuner_init(4, 4, capture, &t) == ncclInvalidArgument && !t);
  setting("NET_SIRCL_CHANNELS", NULL);
  assert(!getenv("NCCL_MAX_NCHANNELS"));
  g.nhosts = hosts;
  assert(sircl_finalize(ctx) == ncclSuccess);
}

int main(void) {
  setting("NET_SIRCL_OOB_ADDR", "127.0.0.1");
  check_channel_tuner();
  const char *deadlines[] = {"NET_SIRCL_CONNECT_TIMEOUT_MS", "NET_SIRCL_REQUEST_TIMEOUT_MS"};
  const char *invalid_deadlines[] = {"", "0", "-1", "+1", " 100", "1x", "2147483648", "999999999999999999999"};
  for (unsigned d = 0; d < 2; ++d) {
    for (unsigned i = 0; i < sizeof invalid_deadlines / sizeof invalid_deadlines[0]; ++i) {
      setting(deadlines[d], invalid_deadlines[i]);
      void *badctx = NULL;
      assert(sircl_init(&badctx, 0, NULL, capture, NULL) == ncclInvalidArgument);
      assert(!badctx && !g.refs && !g.ndevs);
    }
    setting(deadlines[d], NULL);
  }
  /* The peer-wait bound is optional: unset or 0 waits for the peer application as NCCL does. */
  const char *invalid_peer_waits[] = {"", "-1", "+1", " 100", "1x", "2147483648"};
  for (unsigned i = 0; i < sizeof invalid_peer_waits / sizeof invalid_peer_waits[0]; ++i) {
    setting("NET_SIRCL_PEER_WAIT_TIMEOUT_MS", invalid_peer_waits[i]);
    void *badctx = NULL;
    assert(sircl_init(&badctx, 0, NULL, capture, NULL) == ncclInvalidArgument);
    assert(!badctx && !g.refs && !g.ndevs);
    assert(strstr(last_log, "NET_SIRCL_PEER_WAIT_TIMEOUT_MS"));
  }
  const char *peer_waits[] = {NULL, "0", "250"};
  for (unsigned i = 0; i < 3; ++i) {
    setting("NET_SIRCL_PEER_WAIT_TIMEOUT_MS", peer_waits[i]);
    void *okctx = NULL;
    assert(sircl_init(&okctx, 0, NULL, capture, NULL) == ncclSuccess);
    assert(g.peer_wait_timeout_ms == (i == 2 ? 250 : 0) && g.request_timeout_ms == 60000);
    assert(sircl_finalize(okctx) == ncclSuccess);
  }
  setting("NET_SIRCL_PEER_WAIT_TIMEOUT_MS", NULL);
  /* Settings that used to fall back to their default, or be truncated, fail initialization by name. */
  const char *rejected[][2] = {
    {"NET_SIRCL_CHUNK", "0"}, {"NET_SIRCL_CHUNK", "-1"}, {"NET_SIRCL_CHUNK", "64k"},
    {"NET_SIRCL_CHUNK", "1073741825"}, {"NET_SIRCL_SPEED_MBPS", "0"}, {"NET_SIRCL_SPEED_MBPS", "fast"},
    {"NET_SIRCL_TC", "256"}, {"NET_SIRCL_TC", "-1"}, {"NET_SIRCL_RELAXED_ORDERING", "2"},
    {"NET_SIRCL_RELAXED_ORDERING", "yes"}, {"NET_SIRCL_ROUTE_CHECK", "2"}, {"NET_SIRCL_GID_INDEX", "256"},
    {"NET_SIRCL_GID_INDEX", "-1"}, {"NET_SIRCL_GID_INDEX", ""}, {"NET_SIRCL_OOB_ADDR", "not-an-address"},
    {"NET_SIRCL_OOB_ADDR", "10.0.0.300"}, {"NET_SIRCL_OOB_ADDR", "0.0.0.0"},
  };
  for (unsigned i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
    int oob = !strcmp(rejected[i][0], "NET_SIRCL_OOB_ADDR");
    setting(rejected[i][0], rejected[i][1]);
    void *badctx = NULL;
    assert(sircl_init(&badctx, 0, NULL, capture, NULL) == ncclInvalidArgument);
    assert(!badctx && !g.refs && !g.ndevs);
    assert(strstr(last_log, rejected[i][0]));
    setting(rejected[i][0], oob ? "127.0.0.1" : NULL);
  }
  {
    /* Accepted edges: the chunk floor and ceiling, and both ends of the small ranges. */
    setting("NET_SIRCL_CHUNK", "1");
    setting("NET_SIRCL_TC", "255");
    setting("NET_SIRCL_GID_INDEX", "0");
    setting("NET_SIRCL_ROUTE_CHECK", "0");
    setting("NET_SIRCL_RELAXED_ORDERING", "0");
    void *okctx = NULL;
    assert(sircl_init(&okctx, 0, NULL, capture, NULL) == ncclSuccess);
    assert(g.chunk == 4096 && g.traffic_class == 255 && !g.route_check && !g.relaxed_ordering);
    assert(sircl_finalize(okctx) == ncclSuccess);
    setting("NET_SIRCL_CHUNK", "1073741824");
    setting("NET_SIRCL_TC", NULL);
    setting("NET_SIRCL_GID_INDEX", NULL);
    setting("NET_SIRCL_ROUTE_CHECK", NULL);
    setting("NET_SIRCL_RELAXED_ORDERING", NULL);
    assert(sircl_init(&okctx, 0, NULL, capture, NULL) == ncclSuccess);
    assert(g.chunk == 1u << 30 && g.traffic_class == 0 && g.route_check == 1 && g.relaxed_ordering == 1);
    assert(sircl_finalize(okctx) == ncclSuccess);
    setting("NET_SIRCL_CHUNK", NULL);
  }
  {
    /* A forked child (a data-loader worker) inherits the host claim's descriptor. It must not keep the
     * claim: the parent can finalize and initialize again while the child still lives. */
    void *owner = NULL;
    assert(sircl_init(&owner, 0, NULL, capture, NULL) == ncclSuccess);
    assert(g.owner_fd >= 0);
    int hold[2];
    assert(!pipe(hold));
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
      char b;
      close(hold[1]);
      _exit(g.owner_fd < 0 && read(hold[0], &b, 1) == 0 ? 0 : 1); /* lives until the parent is done */
    }
    close(hold[0]);
    assert(sircl_finalize(owner) == ncclSuccess);
    owner = NULL;
    ncclResult_t again = sircl_init(&owner, 0, NULL, capture, NULL);
    if (again != ncclSuccess) fprintf(stderr, "re-init after fork: %d: %s\n", (int)again, last_log);
    assert(again == ncclSuccess); /* refused for as long as the child lives if it kept the claim */
    assert(sircl_finalize(owner) == ncclSuccess);
    close(hold[1]);
    int status = 0;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
  }
  setting("NCCL_IB_TIMEOUT", "13");
  setting("NCCL_IB_RETRY_CNT", "2");
  valid(NULL, NULL, 20, 7); /* NCCL's environment does not override plugin settings. */
  valid("14", "7", 14, 7);
  valid("1", "0", 1, 0);
  valid("31", "7", 31, 7);
  valid("21", "3", 21, 3);
  const char *names[] = {"NET_SIRCL_IB_TIMEOUT", "NET_SIRCL_IB_RETRY_CNT"};
  const char *bad[] = {"", " ", "-1", "+2", "1x", "1.5", "0x14", "2 ", " 2",
                       "32", "256", "999999999999999999999999999999999999999"};
  for (unsigned n = 0; n < sizeof names / sizeof names[0]; ++n) {
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0] + 1; ++i) {
      setting(names[0], NULL);
      setting(names[1], NULL);
      setting(names[n], i < sizeof bad / sizeof bad[0] ? bad[i] : (n ? "8" : "0"));
      void *ctx = NULL;
      assert(sircl_init(&ctx, 0, NULL, capture, NULL) == ncclInvalidArgument);
      assert(!ctx && !g.refs && !g.ndevs);
      assert(strstr(last_log, names[n]));
    }
  }
  valid(NULL, NULL, 20, 7); /* Invalid initialization does not poison a subsequent one. */
  const char *invalid_budgets[] = {"", "0", "65535", "327681", "393216", "-1", "+262144", "262144 ", " 262144",
                                  "1x", "999999999999999999999999999"};
  setting("NET_SIRCL_IB_TIMEOUT", NULL);
  for (unsigned i = 0; i < sizeof invalid_budgets / sizeof invalid_budgets[0]; ++i) {
    setting("NET_SIRCL_RELAY_BUDGET", invalid_budgets[i]);
    void *ctx = NULL;
    assert(sircl_init(&ctx, 0, NULL, capture, NULL) == ncclInvalidArgument);
    assert(!ctx && !g.refs && !g.ndevs);
  }
  const char *valid_budgets[] = {"65536", "262144", "327680"};
  for (unsigned i = 0; i < 3; ++i) {
    setting("NET_SIRCL_RELAY_BUDGET", valid_budgets[i]);
    valid(NULL, NULL, 20, 7);
  }
  setting("NET_SIRCL_RELAY_BUDGET", NULL);
  setting("NET_SIRCL_IB_TIMEOUT", NULL);
  const char *bad_windows[] = {"", "3=0", "3=-1", "3=+1024", "3=1023", "3=1024,3=2048", "3=65536,",
                               "3=65536junk", "63=65536", "3=65536,,4=65536"};
  for (unsigned i = 0; i < sizeof bad_windows / sizeof bad_windows[0]; ++i) {
    setting("NET_SIRCL_WINDOWS", bad_windows[i]);
    void *ctx = NULL;
    assert(sircl_init(&ctx, 0, NULL, capture, NULL) == ncclInvalidArgument);
    assert(!ctx && !g.refs && !g.ndevs);
  }
  setting("NET_SIRCL_WINDOWS", "3=1073741824");
  void *ctx = NULL;
  assert(sircl_init(&ctx, 0, NULL, capture, NULL) == ncclSuccess);
  assert(g.relay_windows[0].cap <= RELAY_BUDGET_DEFAULT / (unsigned)(g.nhosts - 2));
  struct net_sircl_handle old = {.magic = NET_SIRCL_MAGIC, .version = 4};
  void *old_comm = NULL;
  assert(sircl_connect(ctx, 0, &old, &old_comm, NULL) == ncclInvalidArgument && !old_comm);
  struct comm *c = comm_create(0, 1);
  struct net_sircl_meta peer;
  meta_fill(c, &peer);
  peer.position = 3;
  peer.policy ^= 1;
  assert(comm_ready(c, &peer) == ncclRemoteError);
  peer.policy ^= 1;
  peer.position = 63;
  assert(comm_ready(c, &peer) == ncclRemoteError);
  comm_destroy(c);
  assert(sircl_finalize(ctx) == ncclSuccess);

  /* P0-4: poisoned relay window recovers cleanly on fresh sircl_init once drained;
   * active comm defers resource teardown until closed. */
  setting("NET_SIRCL_WINDOWS", NULL);
  void *ctx_a = NULL, *ctx_b = NULL;
  assert(sircl_init(&ctx_a, 0, NULL, capture, NULL) == ncclSuccess);
  struct comm *rc = comm_create(0, 1);
  assert(rc);
  meta_fill(rc, &peer);
  peer.position = 3;
  assert(comm_ready(rc, &peer) == ncclSuccess);
  g.relay_windows[0].error = ncclRemoteError;
  /* Finalizing while comm is open defers teardown until comm_destroy. */
  assert(sircl_finalize(ctx_a) == ncclSuccess);
  assert(g.refs == 0 && g.initialized == 1 && g.active_comms == 1);
  comm_destroy(rc);
  assert(g.initialized == 0 && g.ndevs == 0 && g.active_comms == 0);
  /* Fresh init under another active ref recovers drained relay window error. */
  assert(sircl_init(&ctx_a, 0, NULL, capture, NULL) == ncclSuccess);
  g.relay_windows[0].error = ncclRemoteError;
  assert(sircl_init(&ctx_b, 0, NULL, capture, NULL) == ncclSuccess);
  assert(g.relay_windows[0].error == ncclSuccess);
  assert(sircl_finalize(ctx_b) == ncclSuccess);
  assert(sircl_finalize(ctx_a) == ncclSuccess);

  /* P1-1: failed sircl_init must not leak profile_enabled or profiler.prefix. */
  setting("NET_SIRCL_PROFILE", "/tmp/sircl-should-not-leak");
  setting("NET_SIRCL_IB_TIMEOUT", "invalid");
  assert(sircl_init(&ctx, 0, NULL, capture, NULL) == ncclInvalidArgument);
  assert(!profile_is_enabled() && profiler.prefix == NULL);
  setting("NET_SIRCL_PROFILE", NULL);
  setting("NET_SIRCL_IB_TIMEOUT", NULL);

  /* P1-2: sircl_connect validates device bounds and zeroes sendDevComm. */
  assert(sircl_init(&ctx, 0, NULL, capture, NULL) == ncclSuccess);
  ncclNetDeviceHandle_v12_t *dev_handle = (ncclNetDeviceHandle_v12_t *)1;
  assert(sircl_connect(ctx, -1, &old, &old_comm, &dev_handle) == ncclInvalidArgument && dev_handle == NULL);
  dev_handle = (ncclNetDeviceHandle_v12_t *)1;
  assert(sircl_connect(ctx, g.ndevs, &old, &old_comm, &dev_handle) == ncclInvalidArgument && dev_handle == NULL);
  /* P1-8: lowering relay window cap via NET_SIRCL_WINDOWS proportionally lowers ack_cap. */
  assert(sircl_finalize(ctx) == ncclSuccess);
  setting("NET_SIRCL_WINDOWS", "3=12288");
  assert(sircl_init(&ctx, 0, NULL, capture, NULL) == ncclSuccess);
  assert(g.relay_windows[0].cap <= 12288u);
  assert(g.relay_windows[0].ack_cap <= g.relay_windows[0].cap / 6u);
  assert(sircl_finalize(ctx) == ncclSuccess);

  setting("NET_SIRCL_WINDOWS", NULL);
  setting("NET_SIRCL_ROUTES", "3=emu1/emu0");
  assert(sircl_init(&ctx, 0, NULL, capture, NULL) == ncclInvalidArgument);
  assert(!g.refs && !g.ndevs);
  setting("NET_SIRCL_ROUTES", NULL);
  setting("NET_SIRCL_TOPOLOGY", NULL);
  assert(sircl_init(&ctx, 0, NULL, capture, NULL) == ncclInvalidArgument);
  assert(!g.refs && !g.ndevs);
  puts("net-sircl settings: ranges, lifetime, RTS attributes and error hints exact");
  return 0;
}
