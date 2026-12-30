#!/usr/bin/env bash
set -euo pipefail

test_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
usage() {
    printf 'Usage: bash tests/run_host_tests.sh\n'
    printf 'Run all MLX5/EIC SailSHMEM Host tests.\n'
}

if [[ $# -eq 1 && ( "$1" == --help || "$1" == -h ) ]]; then
    usage
    exit 0
fi
if [[ $# -gt 0 ]]; then
    usage >&2
    exit 2
fi

suites=(
    common/run_ib_pci_path_test.sh
    common/run_ib_registration_test.sh
    common/run_ibgda_provider_runtime_test.sh
    common/run_provider_scope_test.sh
    common/run_transport_cleanup_test.sh
    ibrc/run_ibrc_cq_error_test.sh
    ibrc/run_ibrc_multipath_test.sh
    ibrc/run_ibrc_signal_order_test.sh
    ibrc/run_ibrc_rq_capacity_test.sh
    ibrc/run_ibrc_self_ep_test.sh
    ibrc/run_ibrc_first_proxy_test.sh
    ibgda/run_ibgda_mtu_test.sh
    ibgda/run_ibgda_descriptor_test.sh
    ibgda/run_ibgda_with_ep_test.sh
    ibgda/run_control_alloc_test.sh
)

for suite in "${suites[@]}"; do
    printf 'Running %s\n' "$suite"
    bash "$test_dir/host/$suite"
done

printf 'PASS: %d SailSHMEM Host test suites (normal + UBSan)\n' "${#suites[@]}"
