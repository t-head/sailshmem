/* Exercise production common EP creation/quiet used by IBRC, including self. */
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include "device_host_transport/nvshmem_common_transport.h"
#include "device_host_transport/nvshmem_constants.h"
enum { NVSHMEMX_ERROR_INVALID_VALUE=2, NVSHMEMX_ERROR_INTERNAL=3, NVSHMEMX_ERROR_OUT_OF_MEMORY=4,
       NVSHMEMT_IB_COMMON_WAIT_ALL=2 };
#define INFO(...) ((void)0)
#define TRACE(...) ((void)0)
#define NVSHMEMI_ERROR_JMP(s,c,l,...) do { s=c; goto l; } while (0)
#define NVSHMEMI_NZ_ERROR_JMP(s,c,l,...) do { if(s) {s=c; goto l;} } while (0)
#define NVSHMEMI_NULL_ERROR_JMP(p,s,c,l,...) do { if(!(p)) {s=c; goto l;} } while (0)
using nvshmemt_ib_common_ep_ptr_t = void *;
struct nvshmemt_ib_common_ep_handle { unsigned qpn; };
struct endpoint { unsigned qpn; bool connected; int polls; };
struct nvshmem_transport;
using nvshmem_transport_t=nvshmem_transport *;
struct callbacks {
    int (*ep_create)(void **,int,nvshmem_transport_t);
    int (*ep_get_handle)(nvshmemt_ib_common_ep_handle *,void *);
    int (*ep_connect)(void *,nvshmemt_ib_common_ep_handle *);
};
struct options_t { int IBRC_PROXY_EP_NUM,IB_NUM_RC_PER_DEVICE; };
struct state_t {
    options_t *options; void **ep; int proxy_qp_num,cur_proxy_qp_index,host_ep_index,
    selected_dev_id,cur_ep_index,next_qp_index,cur_default_qp_index,cur_any_qp_index,ep_count;
    callbacks *ib_transport_ftable;
};
using nvshmemt_ib_common_state_t=state_t *;
struct bootstrap { int (*alltoall)(void *,void *,size_t,bootstrap *); int npes; };
struct nvshmem_transport { void *state; int n_pes,my_pe; bootstrap *boot_handle; };
static int creates,connects,poll_error;
static int create(void **out,int,nvshmem_transport_t) {
    *out=new endpoint{static_cast<unsigned>(++creates),false,0}; return 0;
}
static int handle(nvshmemt_ib_common_ep_handle *out,void *p) {
    out->qpn=static_cast<endpoint *>(p)->qpn; return 0;
}
static int connect(void *p,nvshmemt_ib_common_ep_handle *h) {
    auto *ep=static_cast<endpoint *>(p); assert(ep->qpn==h->qpn && !ep->connected);
    ep->connected=true; ++connects; return 0;
}
static int exchange(void *in,void *out,size_t bytes,bootstrap *b) { memcpy(out,in,bytes*b->npes); return 0; }
static int nvshmemt_ib_common_check_poll_avail(nvshmem_transport_t,void *p,int predicate) {
    auto *ep=static_cast<endpoint *>(p); assert(ep->connected && predicate==NVSHMEMT_IB_COMMON_WAIT_ALL);
    ++ep->polls; return poll_error;
}
void *nvshmemt_ib_common_get_ep_from_qp_index(nvshmem_transport_t,int,int);
int nvshmemt_ib_common_connect_endpoints(nvshmem_transport_t,int *,int,int *,int);
int nvshmemt_ib_common_quiet(nvshmem_transport_t,int,int);
int main() {
    for(int npes:{1,2,4}) for(int me=0;me<npes;++me) for(int proxies:{1,2,4}) {
        options_t options={proxies,3}; callbacks ops={create,handle,connect};
        state_t state={}; state.options=&options; state.ib_transport_ftable=&ops;
        bootstrap boot={exchange,npes}; nvshmem_transport t={&state,npes,me,&boot};
        int selected=0; creates=connects=poll_error=0;
        assert(nvshmemt_ib_common_connect_endpoints(&t,&selected,1,nullptr,0)==0);
        assert(creates==npes*(proxies+3) && connects==creates);
        for(int pe=0;pe<npes;++pe) {
            assert(nvshmemt_ib_common_quiet(&t,pe,NVSHMEMX_QP_HOST)==0);
            assert(nvshmemt_ib_common_quiet(&t,pe,NVSHMEMX_QP_DEFAULT)==0);
        }
        for(int i=0;i<creates;++i) assert(static_cast<endpoint *>(state.ep[i])->polls==1);
        // Both selectors cover self. A failed CQ poll must reach the caller.
        poll_error=17;
        assert(nvshmemt_ib_common_quiet(&t,me,NVSHMEMX_QP_HOST)==NVSHMEMX_ERROR_INTERNAL);
        assert(nvshmemt_ib_common_quiet(&t,me,NVSHMEMX_QP_DEFAULT)==NVSHMEMX_ERROR_INTERNAL);
        poll_error=0;
        // Rebase's additional explicit QPs remain independent of default/proxy pools.
        int qp_index=-1;
        assert(nvshmemt_ib_common_connect_endpoints(&t,&selected,1,&qp_index,1)==0);
        assert(qp_index==npes*(proxies+3));
        assert(nvshmemt_ib_common_quiet(&t,NVSHMEMX_PE_ANY,qp_index)==0);
        for(int i=qp_index;i<creates;++i) assert(static_cast<endpoint *>(state.ep[i])->polls==1);
        for(int i=0;i<creates;++i) delete static_cast<endpoint *>(state.ep[i]);
        free(state.ep);
    }
    puts("PASS: self/remote EP creation, proxy/default/explicit quiet and CQ error propagation");
}
