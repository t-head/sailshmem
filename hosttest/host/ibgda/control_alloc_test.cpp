/* Host-only test of the production control-buffer allocation dispatcher,
 * extracted by run_control_alloc_test.sh. The allocators are mocked: this
 * checks alignment policy and argument forwarding, not GPU/driver behavior. */
#include <assert.h>
#include <algorithm>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do {                                                \
    if (!(condition)) {                                                      \
        fprintf(stderr, "FAIL at line %d: %s\n", __LINE__, #condition);        \
        exit(EXIT_FAILURE);                                                 \
    }                                                                       \
} while (0)

enum { IBGDA_MEM_TYPE_GPU, IBGDA_MEM_TYPE_HOST };
static int ibgda_nic_buf_location;
struct ibgda_mem_object {};
static ibgda_mem_object allocated_object;
static int alloc_status;
static struct {
    int calls, mem_type;
    ibgda_mem_object **out;
    size_t size, alignment;
    bool host_mapping;
} trace;

static int record_alloc(int mem_type, ibgda_mem_object **out, size_t size,
                        size_t alignment, bool host_mapping) {
    ++trace.calls;
    trace.mem_type = mem_type;
    trace.out = out;
    trace.size = size;
    trace.alignment = alignment;
    trace.host_mapping = host_mapping;
    if (!alloc_status) *out = &allocated_object;
    return alloc_status;
}

static int ibgda_gpu_mem_alloc(ibgda_mem_object **out, size_t size,
                              size_t alignment, bool host_mapping) {
    return record_alloc(IBGDA_MEM_TYPE_GPU, out, size, alignment, host_mapping);
}

static int ibgda_host_mem_alloc(ibgda_mem_object **out, size_t size,
                               size_t alignment, bool host_mapping) {
    return record_alloc(IBGDA_MEM_TYPE_HOST, out, size, alignment, host_mapping);
}

int ibgda_nic_control_alloc(ibgda_mem_object **, size_t, size_t);

int main() {
    static_assert(IBGDA_GPAGE_SIZE == 65536, "Expected 64 KiB GPU page alignment");
    const size_t alignments[] = {4096, 8192, 65536, 131072};
    const size_t sizes[] = {1, 8192, 262145};
    const int statuses[] = {0, 7};
    const int mem_types[] = {IBGDA_MEM_TYPE_GPU, IBGDA_MEM_TYPE_HOST};
    unsigned int cases = 0;
    for (int mem_type : mem_types) {
        ibgda_nic_buf_location = mem_type;
        for (size_t alignment : alignments) {
            for (size_t size : sizes) {
                for (int status : statuses) {
                    trace = {};
                    alloc_status = status;
                    ibgda_mem_object *object = NULL;
                    CHECK(ibgda_nic_control_alloc(&object, size, alignment) == status);
                    CHECK(trace.calls == 1 && trace.mem_type == mem_type);
                    CHECK(trace.out == &object && trace.size == size);
                    const size_t expected_alignment = alignment;
                    CHECK(trace.alignment == expected_alignment);
                    CHECK(trace.host_mapping == (mem_type == IBGDA_MEM_TYPE_HOST));
                    CHECK(object == (status ? NULL : &allocated_object));
                    ++cases;
                }
            }
        }
    }
    printf("PASS: %u control allocation cases\n", cases);
    return 0;
}
