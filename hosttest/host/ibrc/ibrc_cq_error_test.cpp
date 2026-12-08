/* Compile the production send-progress function with controllable CQEs. */
#include <cassert>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <pthread.h>
#include <atomic>
#include <cstdlib>
#include <thread>
#include <vector>

enum { NVSHMEMX_ERROR_INVALID_VALUE = 1, NVSHMEMX_ERROR_INTERNAL = 3,
       NVSHMEMX_ERROR_OUT_OF_MEMORY = 4, NVSHMEMI_OP_AMO = 5 };
// Error completions only guarantee these fields. In particular, deliberately
// omit opcode so a future diagnostic cannot accidentally read it.
struct ibv_wc { int status; uint64_t wr_id; uint32_t qp_num, vendor_err; };
struct mock_cq { int result; ibv_wc completion; int cqe = 9; };
struct ibrc_send_cq { mock_cq *cq; ibrc_send_cq *next; size_t reserved_send_wr = 0; };
struct ibrc_device {
    ibrc_send_cq *send_cqs, *send_cq_tail;
    struct { void *context; struct { int max_cqe; } device_attr; } common_device;
};
struct ibrc_ep { struct { int tail_op_id; } common_ep; };
struct transport_ibrc_state_t { void *devices; int *dev_ids; int n_dev_ids, log_level; };
using nvshmemt_ib_common_state_t = transport_ibrc_state_t *;
static pthread_mutex_t ibrc_mutex_send_progress = PTHREAD_MUTEX_INITIALIZER;
static std::map<unsigned int, unsigned long> qp_map;
static unsigned long atomics_completed;
static int poll_calls, log_calls;
static char message[512];
static void error_log(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void error_log(const char *format, ...) {
    ++log_calls;
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
}
#define NVSHMEMI_NZ_ERROR_JMP(status, code, label, ...) \
    do { if (status) { error_log(__VA_ARGS__); status = code; goto label; } } while (0)
#define NVSHMEMT_ERRNO_NZ_ERROR_JMP NVSHMEMI_NZ_ERROR_JMP
#define NVSHMEMI_ERROR_JMP(status, code, label, ...) do { error_log(__VA_ARGS__); status = code; goto label; } while (0)
#define NVSHMEMI_NULL_ERROR_JMP(ptr, status, code, label, ...) \
    do { if (!(ptr)) { status = code; goto label; } } while (0)
#define NVSHMEMT_ERRNO_NULL_ERROR_JMP NVSHMEMI_NULL_ERROR_JMP
#define NVSHMEMI_WARN_PRINT(...) error_log(__VA_ARGS__)
static const char *ibrc_wc_status_string(int) { return "mock"; }
#define TRACE(...) ((void)0)
static int ibv_poll_cq(mock_cq *cq, int count, ibv_wc *wc) {
    assert(count == 1);
    ++poll_calls;
    if (cq->result > 0) *wc = cq->completion;
    return cq->result;
}
static int cq_size(int maximum) { return maximum; }
static struct { bool use_single_send_cq; int (*cq_size)(int); } ops = {false, cq_size};
static const auto *ibrc_ops = &ops;
static mock_cq *create_cq(void *, int, void *, void *, int) { return new mock_cq{}; }
static int destroy_cq(mock_cq *cq) { delete cq; return 0; }
static struct {
    mock_cq *(*create_cq)(void *, int, void *, void *, int);
    int (*destroy_cq)(mock_cq *);
} ftable = {create_cq, destroy_cq};
static int get_send_cq(ibrc_device *, int, ibrc_send_cq **);
static void release_send_cq(ibrc_send_cq *, int);
int progress_send(transport_ibrc_state_t *);
static void reset() {
    poll_calls = log_calls = 0;
    message[0] = '\0';
}
static void check_unlocked() {
    assert(pthread_mutex_trylock(&ibrc_mutex_send_progress) == 0);
    assert(pthread_mutex_unlock(&ibrc_mutex_send_progress) == 0);
}
static void concurrent_creation_and_progress() {
    ibrc_device device = {};
    device.common_device.device_attr.max_cqe = 9;
    int id = 0;
    transport_ibrc_state_t state = {&device, &id, 1, 0};
    std::atomic<bool> start{false}, done{false};
    reset();
    std::thread poller([&] {
        while (!start.load()) std::this_thread::yield();
        do { assert(progress_send(&state) == 0); } while (!done.load());
    });
    std::vector<std::thread> creators;
    for (int worker = 0; worker < 4; ++worker) {
        creators.emplace_back([&] {
            while (!start.load()) std::this_thread::yield();
            for (int i = 0; i < 128; ++i) {
                ibrc_send_cq *entry = nullptr;
                assert(get_send_cq(&device, 1, &entry) == 0);
                if (i % 2 == 0) release_send_cq(entry, 1);
            }
        });
    }
    start.store(true);
    for (auto &creator : creators) creator.join();
    done.store(true);
    poller.join();
    size_t reserved = 0;
    assert(poll_calls > 0 && log_calls == 0);
    while (device.send_cqs) {
        auto *entry = device.send_cqs;
        device.send_cqs = entry->next;
        assert(entry->reserved_send_wr <= 8);
        reserved += entry->reserved_send_wr;
        destroy_cq(entry->cq);
        free(entry);
    }
    assert(reserved == 4 * 64);
    check_unlocked();
    puts("PASS: concurrent CQ allocation/reservation/rollback and send progress");
}
int main() {
    mock_cq queues[2] = {{1, {5, 0x123456789abcdef0ULL, 0x123, 0x456}}, {0, {}}};
    ibrc_send_cq entries[2] = {{&queues[0], nullptr}, {&queues[1], nullptr}};
    ibrc_device devices[2] = {};
    devices[0].send_cqs = &entries[0];
    devices[1].send_cqs = &entries[1];
    int ids[] = {0, 1};
    transport_ibrc_state_t state = {devices, ids, 2, 0};

    reset();
    assert(progress_send(&state) == NVSHMEMX_ERROR_INTERNAL);
    assert(log_calls == 1 && poll_calls == 1);
    assert(strstr(message, "completion status: 5 (mock)"));
    assert(!strstr(message, "opcode"));
    check_unlocked();

    queues[0].result = -1;
    reset();
    assert(progress_send(&state) == NVSHMEMX_ERROR_INTERNAL);
    assert(log_calls == 1 && poll_calls == 1);
    check_unlocked();

    queues[0].result = 0;
    reset();
    assert(progress_send(&state) == 0);
    assert(log_calls == 0 && poll_calls == 2);
    check_unlocked();

    ibrc_ep ep = {};
    qp_map[0x123] = reinterpret_cast<unsigned long>(&ep);
    queues[0] = {1, {0, NVSHMEMI_OP_AMO, 0x123, 0}};
    devices[1].send_cqs = nullptr;
    reset();
    assert(progress_send(&state) == 0);
    assert(log_calls == 0 && poll_calls == 1 && ep.common_ep.tail_op_id == 1);
    assert(atomics_completed == 1); // rebase also supports CPU-accessible atomic buffers.
    check_unlocked();
    ibrc_ep second_ep = {};
    qp_map[0x124] = reinterpret_cast<unsigned long>(&second_ep);
    queues[1] = {1, {0, 0, 0x124, 0}};
    entries[0].next = &entries[1];
    reset();
    assert(progress_send(&state) == 0);
    assert(poll_calls == 2 && ep.common_ep.tail_op_id == 2 && second_ep.common_ep.tail_op_id == 1);
    assert(atomics_completed == 2);
    check_unlocked();

    queues[1].completion.status = 5;
    reset();
    assert(progress_send(&state) == NVSHMEMX_ERROR_INTERNAL);
    assert(log_calls == 1 && poll_calls == 2);
    assert(ep.common_ep.tail_op_id == 3 && second_ep.common_ep.tail_op_id == 1);
    check_unlocked();
    puts("PASS: CQ error diagnostics, linked-CQ progress, QP retirement and unlock");
    concurrent_creation_and_progress();
}
