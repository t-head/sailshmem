/* Exercise extracted production cleanup functions with injected Host failures. */
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <cstdarg>
#include <string>
#include <vector>

#define NVSHMEMI_ERROR_PRINT(...) ((void)0)
#define NVSHMEMI_WARN_PRINT(...) warning_log(__VA_ARGS__)
#define INFO(...) ((void)0)
#define NVSHMEMI_NZ_ERROR_JMP(status, code, label, ...) \
    do { if (status) { status = code; goto label; } } while (0)

namespace cq_cleanup {
enum { NVSHMEMX_SUCCESS = 0, NVSHMEMX_ERROR_INTERNAL = 7 };
struct nvshmemt_ibgda_state_t {};
struct ibgda_mem_object {
    bool has_nic_mapping;
    bool fail_unmap;
    int unmaps = 0;
    int frees = 0;
};
struct ibgda_cq { ibgda_mem_object *dbr_mobject; ibgda_mem_object *cq_mobject; };
static int ibgda_mobject_nic_unmap(ibgda_mem_object *object) {
    assert(object->has_nic_mapping && object->frees == 0);
    ++object->unmaps;
    if (object->fail_unmap) return 31;
    object->has_nic_mapping = false;
    return 0;
}
static void ibgda_nic_control_free(ibgda_mem_object *object) {
    assert(!object->has_nic_mapping && object->frees == 0);
    ++object->frees;
}
int ibgda_destroy_cq_mobjects(ibgda_cq *);

static void run() {
    for (int present = 0; present < 4; ++present) {
        for (int failures = 0; failures < 4; ++failures) {
            ibgda_mem_object objects[] = {{true, bool(failures & 1)},
                                         {true, bool(failures & 2)}};
            ibgda_cq device = {present & 1 ? &objects[0] : nullptr,
                                   present & 2 ? &objects[1] : nullptr};
            int status = ibgda_destroy_cq_mobjects(&device);
            assert(status == ((present & failures) ? NVSHMEMX_ERROR_INTERNAL : 0));
            for (int i = 0; i < 2; ++i) {
                bool exists = present & (1 << i);
                bool failed = failures & (1 << i);
                assert(objects[i].unmaps == int(exists));
                assert(objects[i].frees == int(exists && !failed));
                auto *remaining = i ? device.cq_mobject
                                    : device.dbr_mobject;
                assert(remaining == (exists && failed ? &objects[i] : nullptr));
                objects[i].fail_unmap = false;
            }
            // Successful objects are not freed twice; failed mappings remain retryable.
            assert(ibgda_destroy_cq_mobjects(&device) == 0);
            assert(!device.dbr_mobject && !device.cq_mobject);
            for (int i = 0; i < 2; ++i) assert(objects[i].frees == int(bool(present & (1 << i))));
        }
    }
    // Providers such as EIC have no separate NIC mapping/unmap callback.
    ibgda_mem_object objects[] = {{false, false}, {false, false}};
    ibgda_cq device = {&objects[0], &objects[1]};
    assert(ibgda_destroy_cq_mobjects(&device) == 0);
    assert(objects[0].frees == 1 && objects[1].frees == 1);
    assert(objects[0].unmaps == 0 && objects[1].unmaps == 0);
    puts("PASS: independent CQ cleanup, retained failed mappings, cleared pointers and EIC path");
}
}  // namespace cq_cleanup

namespace ibrc_cq_cleanup {
enum { NVSHMEMX_ERROR_INTERNAL = 7 };
struct ibv_cq { int destroys; bool fail; };
struct ibrc_send_cq { ibv_cq *cq; ibrc_send_cq *next; };
struct ibrc_device {
    ibv_cq *recv_cq;
    ibrc_send_cq *send_cqs, *send_cq_tail;
    ibv_cq *bpool_mr, *srq;
    struct { ibv_cq *pd, *context; } common_device;
};
struct ibrc_state { void *devices; int n_dev_ids; int *dev_ids; };
using nvshmemt_ib_common_state_t = ibrc_state *;
static std::vector<std::string> warnings;
static void warning_log(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void warning_log(const char *format, ...) {
    char message[256];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    warnings.emplace_back(message);
}
static int destroy_cq(ibv_cq *cq) {
    assert(cq && cq->destroys == 0);
    ++cq->destroys;
    return cq->fail ? 7 : 0;
}
static struct {
    int (*destroy_cq)(ibv_cq *);
    int (*dereg_mr)(ibv_cq *);
    int (*destroy_srq)(ibv_cq *);
    int (*dealloc_pd)(ibv_cq *);
    int (*close_device)(ibv_cq *);
} ftable = {destroy_cq, destroy_cq, destroy_cq, destroy_cq, destroy_cq};
static int destroy_cqs(ibrc_device *, int);
static int destroy_devices(nvshmemt_ib_common_state_t);

static void run() {
    for (int sends = 0; sends <= 3; ++sends) {
        // -2: absent receive CQ; -1: separate receive CQ; >=0: shared send CQ.
        for (int receive = -2; receive < sends; ++receive) {
            for (int failure = -1; failure < 4; ++failure) {
                ibv_cq queues[4] = {};
                for (int i = 0; i < 4; ++i) queues[i].fail = i == failure;
                ibrc_device device = {};
                for (int i = 0; i < sends; ++i) {
                    auto *entry = static_cast<ibrc_send_cq *>(calloc(1, sizeof(ibrc_send_cq)));
                    assert(entry);
                    entry->cq = &queues[i];
                    if (device.send_cq_tail) {
                        device.send_cq_tail->next = entry;
                    } else {
                        device.send_cqs = entry;
                    }
                    device.send_cq_tail = entry;
                }
                device.recv_cq = receive == -2 ? nullptr
                                 : receive == -1 ? &queues[3] : &queues[receive];
                warnings.clear();
                int status = destroy_cqs(&device, 2);
                assert(!device.recv_cq && !device.send_cqs && !device.send_cq_tail);
                int expected_errors = 0;
                for (int i = 0; i < 4; ++i) {
                    bool used = i < sends || (receive == -1 && i == 3);
                    assert(queues[i].destroys == int(used));
                    expected_errors += int(used && i == failure);
                }
                assert(status == (expected_errors ? 7 : 0));
                assert(warnings.size() == static_cast<size_t>(expected_errors));
                if (expected_errors) {
                    char pointer[32];
                    snprintf(pointer, sizeof(pointer), "%p", (void *)&queues[failure]);
                    assert(warnings[0].find(pointer) != std::string::npos);
                    assert(warnings[0].find("device 2") != std::string::npos);
                }
                assert(destroy_cqs(&device, 2) == 0);
            }
        }
    }
    puts("PASS: IBRC CQ cleanup handles separate/shared/absent receive CQ and destroy errors");

    // Every resource and later device must be attempted after any cleanup error.
    for (int failure = -1; failure <= 28; ++failure) {
        ibrc_device devices[4] = {};
        ibv_cq resources[4][7] = {};
        for (int dev = 0; dev < 4; ++dev) {
            for (int resource = 0; resource < 7; ++resource)
                resources[dev][resource].fail = failure == dev * 7 + resource || failure == 28;
            devices[dev].bpool_mr = &resources[dev][0];
            devices[dev].srq = &resources[dev][1];
            devices[dev].recv_cq = &resources[dev][2];
            for (int send = 3; send <= 4; ++send) {
                auto *entry = static_cast<ibrc_send_cq *>(calloc(1, sizeof(ibrc_send_cq)));
                assert(entry);
                entry->cq = &resources[dev][send];
                if (devices[dev].send_cq_tail) devices[dev].send_cq_tail->next = entry;
                else devices[dev].send_cqs = entry;
                devices[dev].send_cq_tail = entry;
            }
            devices[dev].common_device.pd = &resources[dev][5];
            devices[dev].common_device.context = &resources[dev][6];
        }
        int ids[] = {2, 0, 3, 1};
        ibrc_state state = {devices, 4, ids};
        warnings.clear();
        assert(destroy_devices(&state) == (failure < 0 ? 0 : NVSHMEMX_ERROR_INTERNAL));
        assert(warnings.size() == (failure < 0 ? 0u : failure == 28 ? 28u : 1u));
        for (int dev = 0; dev < 4; ++dev) {
            for (int resource = 0; resource < 7; ++resource)
                assert(resources[dev][resource].destroys == 1);
            assert(!devices[dev].bpool_mr && !devices[dev].srq && !devices[dev].recv_cq);
            assert(!devices[dev].send_cqs && !devices[dev].send_cq_tail);
            assert(!devices[dev].common_device.pd && !devices[dev].common_device.context);
        }
        assert(destroy_devices(&state) == 0);
    }
    puts("PASS: all device resources and subsequent devices cleaned after injected errors");
}
}  // namespace ibrc_cq_cleanup

int main() {
    cq_cleanup::run();
    ibrc_cq_cleanup::run();
}
