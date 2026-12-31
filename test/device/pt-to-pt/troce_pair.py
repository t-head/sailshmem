# Copyright (c) 2026 T-Head (Shanghai) Semiconductor Co., Ltd. All rights reserved.
# SPDX-License-Identifier: Apache-2.0

"""Launch only on the reserved test host. FD channels carry the UID and barriers only."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
import struct
import subprocess
import time


def check(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def receive(sock, n):
    data = sock.recv(n, socket.MSG_WAITALL)
    check(len(data) == n, "rank exited before the requested barrier")
    return data


def counters(ports):
    result = {}
    for port in ports:
        name, idx = port.split(":")
        base = Path("/sys/class/infiniband") / name / "ports" / idx
        check("ACTIVE" in (base / "state").read_text(), port + " is down")
        result[port] = {}
        for group in ["counters", "hw_counters"]:
            for path in sorted((base / group).glob("*")):
                try:
                    result[port][group + "/" + path.name] = int(path.read_text())
                except (OSError, ValueError):
                    pass
    return result


def sample(step, ports, out):
    sample = {"monotonic": time.monotonic(), "ports": counters(ports)}
    for name in ["cpu.max", "cpu.stat", "cpuset.cpus.effective"]:
        path = Path("/sys/fs/cgroup") / name
        if path.exists():
            sample[name] = path.read_text()
    (out / (step + ".json")).write_text(json.dumps(sample, indent=2))
    return sample["ports"]


def summarize(samples, ports, out):
    rows = {}
    steps = list(samples)
    for a, b in zip(steps, steps[1:]):
        for port in ports:
            begin, end = samples[a][port], samples[b][port]
            delta = {k: end[k] - v for k, v in begin.items() if k in end}
            rows.setdefault(a + "-" + b, {})[port] = delta
    (out / "deltas.json").write_text(json.dumps(rows, indent=2))
    for interval, changes in rows.items():
        for port, delta in changes.items():
            print(interval, port, json.dumps({k: v for k, v in delta.items() if v}, sort_keys=True))
            if interval == "idle-A":
                for direction in ["xmit", "rcv"]:
                    check(delta.get("counters/port_" + direction + "_packets") == 0,
                          port + " background traffic before AMO")
            if interval == "A-B":
                for direction in ["xmit", "rcv"]:
                    check(delta.get("counters/port_" + direction + "_packets", 0) > 0,
                          port + " missing traffic in " + direction)
            for key in ["port_xmit_discards", "port_rcv_errors"]:
                check("counters/" + key in delta, port + " missing " + key)
            for key in ["port_xmit_discards", "port_rcv_errors", "link_downed", "symbol_error"]:
                check(delta.get("counters/" + key, 0) == 0, interval + " " + port + " error " + key)
            for key in ["local_ack_timeout_err", "packet_seq_err", "req_cqe_err", "resp_cqe_err"]:
                check(delta.get("hw_counters/" + key, 0) == 0, interval + " " + port + " error " + key)


def libraries(proc, out, rank, prefix, direct, peer_plugins):
    libs = set()
    for line in Path("/proc/%d/maps" % proc.pid).read_text().splitlines():
        path = line.split()[-1]
        if path.startswith("/") and any(k in path for k in ["sailshmem", "libtroce", "libibverbs"]):
            libs.add(path)
    with (out / ("rank%d.maps" % rank)).open("w") as f:
        for path in sorted(libs):
            print(hashlib.sha256(Path(path).read_bytes()).hexdigest(), path, file=f)
    if os.getenv("MATCHED_VERBS_PREFIX"):
        for component in ("libibverbs.so", "libtroce.so"):
            mapped = [path for path in libs if Path(path).name.startswith(component)]
            check(mapped and all(path.startswith(os.environ["MATCHED_VERBS_PREFIX"] + "/")
                                 for path in mapped), "unexpected " + component)
    for component in ["sailshmem_host", "sailshmem_transport_" + ("ibgda" if direct else "ibrc")]:
        root = peer_plugins if rank == 1 and peer_plugins and "_transport_" in component else prefix
        check(any(path.startswith(root + "/") and component in Path(path).name for path in libs),
              "missing test build of " + component)
    check(any("libtroce" in Path(path).name for path in libs), "missing TROCE provider")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    parser.add_argument("prefix")
    parser.add_argument("output", type=Path)
    parser.add_argument("transport", choices=["ibgda", "ibrc"])
    parser.add_argument("mode", choices=["legacy", "masked", "mixed", "probe"])
    parser.add_argument("ports", nargs=2)
    parser.add_argument("--cards", nargs=2, type=int, default=[0, 1])
    parser.add_argument("--peer-plugins", help="directory of ABI-compatible pre-patch transport plugins")
    args = parser.parse_args()
    if args.peer_plugins:
        check(args.mode == "legacy", "run pre-patch transport peers in legacy mode")
        args.peer_plugins = str(Path(args.peer_plugins).resolve())
    ports, out = args.ports, args.output
    check(len(set(ports)) == 2 and len(set(args.cards)) == 2, "need two ports and two PPUs")
    out.mkdir()
    direct, masked = args.transport == "ibgda", args.mode == "masked"
    procs, channels, logs = [], [], []
    samples = {}
    try:
        (out / "parameters.json").write_text(json.dumps({
            "cards": args.cards, "ports": ports, "transport": args.transport, "mode": args.mode,
            "peer_plugins": args.peer_plugins,
            "binary_sha256": hashlib.sha256(Path(args.binary).read_bytes()).hexdigest(),
            "launcher_sha256": hashlib.sha256(Path(__file__).read_bytes()).hexdigest()}, indent=2))
        samples["start"] = sample("start", ports, out)
        for rank in range(2):
            env = dict(os.environ)
            env.update(PPU_INDEX=str(args.cards[rank]), SAILSHMEM_HCA_LIST=ports[rank],
                       SAILSHMEM_DISABLE_P2P="1", SAILSHMEM_BOOTSTRAP="UID",
                       SAILSHMEM_BOOTSTRAP_UID_SOCK_IFNAME="lo", SAILSHMEM_DEBUG="INFO",
                       SAILSHMEM_DISABLE_GDRCOPY="1", SAILSHMEM_REMOTE_TRANSPORT="ibrc",
                       SAILSHMEM_IB_ENABLE_IBGDA=str(int(direct)), SAILSHMEM_IBGDA_NUM_RC_PER_PE="1",
                       SAILSHMEM_QP_DEPTH="1024", SAILSHMEM_IBGDA_RC_MAP_BY="cta",
                       SAILSHMEM_DISABLE_IB_NATIVE_ATOMICS=str(int(rank == 1 and args.mode == "mixed")))
            if rank == 1 and args.peer_plugins:
                env["LD_LIBRARY_PATH"] = args.peer_plugins + ":" + env.get("LD_LIBRARY_PATH", "")
            log = (out / ("rank%d.log" % rank)).open("wb")
            logs.append(log)
            channel, child = socket.socketpair()
            channels.append(channel)
            channel.settimeout(120)
            with child:
                procs.append(subprocess.Popen(
                    [args.binary, str(int(direct)), str(3 if args.mode == "probe" else 2 if args.mode == "mixed" else int(masked)), str(rank), str(child.fileno())],
                    env=env, pass_fds=(child.fileno(),), stdout=log, stderr=subprocess.STDOUT))
        size, = struct.unpack("=I", receive(channels[0], 4))
        check(0 < size <= 4096, "invalid UID size")
        channels[1].sendall(receive(channels[0], size))
        for step in ("ABE" if args.mode == "probe" or (not direct and args.mode == "mixed") else "ABCDE"):
            for channel in channels:
                check(receive(channel, 1) == step.encode(), "rank barrier mismatch")
            if step == "A":
                for rank, proc in enumerate(procs):
                    libraries(proc, out, rank, str(Path(args.prefix).resolve()), direct, args.peer_plugins)
                if shutil.which("rdma"):
                    with (out / "connected.txt").open("w") as f:
                        subprocess.run(["rdma", "res", "show", "qp"], stdout=f, stderr=subprocess.STDOUT)
                time.sleep(1.25)
                samples["idle"] = sample("idle", ports, out)
            # Both ranks are waiting on the control socket. Let cached driver
            # counters refresh before closing the window for this operation.
            time.sleep(1.25)
            samples[step] = sample(step, ports, out)
            for channel in channels:
                channel.sendall(step.encode())
        for rank, proc in enumerate(procs):
            check(proc.wait(timeout=90) == 0, "rank %d failed" % rank)
            check("PASS rank=%d " % rank in (out / ("rank%d.log" % rank)).read_text(errors="replace"),
                  "missing rank PASS")
        time.sleep(1)
        samples["exit"] = sample("exit", ports, out)
        summarize(samples, ports, out)
        print("PASS pair", args.transport, args.mode, ports)
    finally:
        for channel in channels:
            channel.close()
        for proc in procs:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    proc.kill()
                    proc.wait()
        for log in logs:
            log.close()
        (out / "returncodes.json").write_text(json.dumps([p.returncode for p in procs]))
        if "exit" not in samples:
            sample("failure", ports, out)


if __name__ == "__main__":
    main()
