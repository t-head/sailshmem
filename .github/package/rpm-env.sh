#!/usr/bin/env bash
# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0
# Sourced inside the disposable PCCL base container. Do not use the image's
# intranet yum sources, or install EL7 packages into EL8/ALinux targets.
set -eo pipefail
mirror=https://mirrors.aliyun.com
mkdir -p /etc/yum.repos.d/image-original
for f in /etc/yum.repos.d/*.repo; do
    [[ ! -f $f ]] || mv "$f" /etc/yum.repos.d/image-original/
done
repo() {
    printf '[%s]\nname=%s\nbaseurl=%s\nenabled=1\ngpgcheck=1\ngpgkey=%s\nsslcacert=/inputs/ca.crt\n' \
        "$1" "$1" "$2" "$3" > "/etc/yum.repos.d/$1.repo"
}
export CURL_CA_BUNDLE=/inputs/ca.crt
if [[ $TARGET_OS == alios7u2 ]]; then
    vault=$mirror/centos-vault/7.9.2009
    key=$vault/os/x86_64/RPM-GPG-KEY-CentOS-7
    repo centos-os "$vault/os/x86_64/" "$key"
    repo centos-updates "$vault/updates/x86_64/" "$key"
    repo centos-extras "$vault/extras/x86_64/" "$key"
    repo epel "$mirror/epel-archive/7/x86_64/" "$mirror/epel/RPM-GPG-KEY-EPEL-7"
    scl_key=https://www.centos.org/keys/RPM-GPG-KEY-CentOS-SIG-SCLo
    repo scl "$vault/sclo/x86_64/rh/" "$scl_key"
else
    # The alios8u base image reports itself as ALinux 3 (as in PCCL).
    major=3; suffix=''
    if [[ $TARGET_OS == afa4 ]]; then major=4; suffix=/os; fi
    for channel in os updates plus; do
        repo "alinux-$channel" "$mirror/alinux/$major/$channel/x86_64$suffix/" \
             "$mirror/alinux/$major/RPM-GPG-KEY-ALINUX-$major"
    done
    if [[ $major == 3 ]]; then
        # python38 and python38-libs are modular RPMs, absent from os/updates/plus.
        repo alinux-module "$mirror/alinux/3/module/x86_64/" "$mirror/alinux/3/RPM-GPG-KEY-ALINUX-3"
    fi
fi
yum clean all
yum install -y tar gzip bzip2 make git which file perl ca-certificates boost-devel numactl-devel
if [[ $TARGET_OS == alios7u2 ]]; then
    # Do not trust the image's unversioned python/python3 links. Keep yum's
    # Python 2 untouched and install the EL7 interpreter under its own name.
    yum install -y python3
elif ! command -v python3 >/dev/null; then
    if [[ -x /usr/libexec/platform-python ]]; then
        ln -s /usr/libexec/platform-python /usr/local/bin/python3
    else
        yum install -y python3
    fi
fi
if [[ $TARGET_OS == alios7u2 ]]; then
    yum install -y yum-utils cpio glibc-devel libmpc mpfr libibverbs-devel librdmacm-devel openmpi
    # Avoid replacing the base image's compiler RPMs for the SCL and MPI headers.
    # Install only build-time payloads from signed, checked, OS-matching RPMs.
    mkdir -p /tmp/build-rpms
    curl -fsSL "$scl_key" -o /tmp/scl.key
    rpm --import /tmp/scl.key
    yumdownloader --archlist=x86_64,noarch --destdir=/tmp/build-rpms \
        devtoolset-11-{runtime,gcc,gcc-c++,libstdc++-devel,binutils} \
        "openmpi-devel-$(rpm -q --qf '%{VERSION}-%{RELEASE}' openmpi)"
    for rpm_file in /tmp/build-rpms/*.rpm; do
        rpmkeys --checksig "$rpm_file"
        (cd / && rpm2cpio "$rpm_file" | cpio -idmu --quiet)
    done
    export PATH="/opt/rh/devtoolset-11/root/usr/bin:$PATH"
    # SCL names its compilers gcc/g++; CMake in this repo requests cc/c++.
    mkdir -p /opt/ci-bin /opt/ci-lib
    ln -s "$(command -v gcc)" /opt/ci-bin/cc
    ln -s "$(command -v g++)" /opt/ci-bin/c++
    ln -s /usr/bin/python3.6 /opt/ci-bin/python3
    export PATH="/opt/ci-bin:$PATH"
    tar -xjf /inputs/libstdcxx.tar.bz2 -C /tmp lib/libstdc++.so.6.0.30
    cp /tmp/lib/libstdc++.so.6.0.30 /opt/ci-lib/libstdc++.so.6
    # The loader uses the SONAME; the link driver searches for libstdc++.so.
    ln -s libstdc++.so.6 /opt/ci-lib/libstdc++.so
    export LD_LIBRARY_PATH="/opt/ci-lib:${LD_LIBRARY_PATH:-}"
else
    yum install -y gcc gcc-c++ openmpi openmpi-devel rdma-core rdma-core-devel
    if [[ $TARGET_OS == alios8u2 || $TARGET_OS == afa3 ]]; then
        # The HPN AL8 rdma-core/pyverbs packages require Python 3.8, not
        # platform-python (3.6). Match the module's declared platform stream.
        dnf -y --setopt=module_platform_id=platform:al8 module enable python38:3.8
        dnf -y --setopt=module_platform_id=platform:al8 install python38 python38-libs libnl3-devel systemd
        /usr/bin/python3.8 -c 'import sys; assert sys.version_info[:2] == (3, 8)'
        rpm -q --provides python38 | grep -Fx 'python(abi) = 3.8'
        for capability in /usr/bin/python3.8 'libpython3.8.so.1.0()(64bit)' \
                          'pkgconfig(libnl-3.0)' 'pkgconfig(libnl-route-3.0)' systemd; do
            rpm -q --whatprovides "$capability"
        done
    fi
fi
if ! perl -MTie::File -e 1; then
    export PERL5LIB="/usr/share/perl5/vendor_perl:/usr/share/perl5:${PERL5LIB:-}"
    perl -MTie::File -e 1 || yum install -y perl-Tie-File
fi
