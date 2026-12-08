# Contributing to SAILSHMEM tests

## What is an unit test ?
A unit-test under `test/unit` is limited to testing 1 top-level SAILSHMEM internal API and mocking rest of the code/framework to bootstrap/teardown the aforementioned API to run either on bare-metal env or in a namespaced env (docker, VM, etc) with installed dependencies. Typically, these are rarely to never ran on GPU/NIC device. The test could include or depend directly on any SAILSHMEM internal header files.

## What is a functional test?

A functional test checks the behavior of one or more public SAILSHMEM APIs and
typically runs on hardware. See [host/](host/) and [device/](device/) for
examples. Write these tests against public headers and APIs.

## What is an integration test?

An integration test checks how an application or another library uses SAILSHMEM
through its public APIs. See [apps/](apps/) for application and interoperability
examples. These tests can run on one or more nodes.

## IBRC with_ep regression

Build the `device_with_ep` target and run `device/pt-to-pt/with_ep` with at least
two PEs. To exercise the CPU proxy, set `SAILSHMEM_REMOTE_TRANSPORT=ibrc`,
`SAILSHMEM_IB_ENABLE_IBGDA=0`, and `SAILSHMEM_DISABLE_P2P=1`. Cover the combinations
of `SAILSHMEM_IBRC_PROXY_EP_NUM=1,2`, `SAILSHMEM_IB_NUM_RC_PER_DEVICE=1,2`, and
`SAILSHMEM_IBRC_PROXY_DISABLE_FENCE=0,1`.

For the DeepEP `tests/test_internode.py` pattern (`num_sms=24`), also run with
`SAILSHMEM_IBRC_PROXY_EP_NUM=12`. The test first exercises up to 12 concurrent
fixed endpoints with 256 rounds of int/int8 warp put, all-lane fence, tail ADD
from zero/nonzero lanes, and reverse head-credit ADD before reusing buffers.
This is a focused API regression, not the full DeepEP Python test. DeepEP must
set `SAILSHMEM_IBRC_PROXY_EP_NUM` to at least `num_sms / 2` and use the
`SAILSHMEM_IBRC_PROXY_DISABLE_FENCE` spelling; the older `NVSHMEM_IBRC_PROXY_*`
names do not configure these SAILSHMEM extensions.

Set `SAILSHMEM_DEBUG=TRACE` to inspect the `IBRC proxy configuration` line after
the initial endpoints connect. It reports the parsed proxy-QP count, whether
each setting was explicitly provided, the effective count after clamping,
the disable-fence value, and the connected proxy/default QPs per peer. It also
reports whether either ignored `NVSHMEM_IBRC_PROXY_*` environment variable is
present. `provided=1` can come from a configuration file or the environment;
the printed value is the one used by the transport. This line is suppressed
at `INFO` and lower levels. TRACE also enables existing per-operation logs,
so use it for diagnosis rather than performance measurements.

The test checks payload publication before quiet/barrier, then uses 32 CTAs per
PE to submit 8192 iterations each of mixed AMO, inline put, and warp put requests.
The proxy request traffic exceeds 16 MiB per PE, crossing the 4 MiB channel
boundary at least four times. Nonfetch AMOs, default QPs, fixed proxy endpoints,
and round-robin proxy selection are covered. Set `NVSHMEMTEST_WITH_EP_FETCH=1`
to also test fetch AMOs when GDRCopy or a CPU-accessible heap is available;
IBRC native atomics alone do not support this fetch path. A final quiet/barrier
precedes checks of the atomic totals and transferred data.

For the SYSMEM fetch configuration, use `SAILSHMEM_HEAP_KIND=SYSMEM`,
`SAILSHMEM_DISABLE_HGGC_VMM=1`, and `SAILSHMEM_DISABLE_IB_NATIVE_ATOMICS=1`
so both signal and fetch operations use CPU-accessible memory and send-based
atomics.

Proxy AMO v2 uses distinct opcodes and a 40-byte base request (48 bytes with an
explicit QP). Rebuild applications, the device library (including bitcode/JIT
artifacts), and the host library together when upgrading. The older AMO opcodes
were used with two different lengths, so new hosts reject them with an
`Incompatible legacy proxy AMO request` diagnostic before parsing their payload.
New device libraries check the host's proxy protocol version before initializing
GPU work; hosts without the query are rejected. A new host terminates immediately
on a legacy request, avoiding runtime cleanup that could wait on the rejected
GPU operation. Cross-version negative tests must terminate with these diagnostics,
not hang or silently process a request at the wrong offset. JIT/bitcode modules
must also be rebuilt; the opcode check guards their requests on a new host.
