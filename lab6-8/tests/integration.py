"""Exercise the Linux controller and real worker processes over ZeroMQ IPC."""

import argparse
import os
from pathlib import Path
import re
import selectors
import signal
import subprocess
import tempfile
from time import monotonic, sleep


LAB = Path(__file__).resolve().parents[1]
CONTROLLER = LAB / "build" / "controller"
SYSCALLS = (
    "execve,clone,clone3,bind,connect,accept4,sendto,recvfrom,sendmsg,recvmsg,"
    "poll,ppoll,kill,wait4,signalfd4,unlink,unlinkat"
)


class Session:
    def __init__(self, trace=None):
        self.trace = trace
        self.transcript = []
        self.buffer = b""
        self.diagnostics = tempfile.TemporaryFile(mode="w+t", encoding="utf-8")
        command = [str(CONTROLLER), "--verbose"]
        if trace:
            command = ["strace", "-f", "-qq", "-tt", "-yy", "-s", "100", "-e",
                       f"trace={SYSCALLS}", "-o", str(trace), *command]
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=self.diagnostics, start_new_session=True)
        self.ready = selectors.DefaultSelector()
        self.ready.register(self.process.stdout, selectors.EVENT_READ)

    def send(self, *lines):
        self.transcript.extend(f"> {line}" for line in lines)
        self.process.stdin.write(("\n".join(lines) + "\n").encode())
        self.process.stdin.flush()

    def read(self):
        deadline = monotonic() + 6
        while b"\n" not in self.buffer:
            if not self.ready.select(max(0, deadline - monotonic())):
                raise TimeoutError("No reply from controller\n" + "\n".join(self.transcript))
            chunk = os.read(self.process.stdout.fileno(), 8192)
            if not chunk:
                raise RuntimeError("Controller closed stdout\n" + "\n".join(self.transcript))
            self.buffer += chunk
        line, self.buffer = self.buffer.split(b"\n", 1)
        result = line.decode()
        self.transcript.append(result)
        return result

    def expect(self, result, *lines):
        if lines:
            self.send(*lines)
        actual = self.read()
        assert actual == result, (actual, result, lines)

    def create(self, id, parent=None):
        command = f"create {id}" if parent is None else f"create {id} {parent}"
        self.send(command)
        result = self.read()
        assert re.fullmatch(r"Ok: [1-9][0-9]*", result), result
        return int(result.removeprefix("Ok: "))

    def signal(self, pid, name):
        argument = "9" if name == "KILL" else name
        self.transcript.append(f"$ kill -{argument} {pid}")
        marker = re.compile(rf"^{pid} .*--- stopped by SIGSTOP ---", re.M)
        prior_stops = len(marker.findall(self.trace.read_text())) if self.trace and name == "STOP" else 0
        os.kill(pid, signal.Signals[f"SIG{name}"])
        if name != "STOP":
            return
        deadline = monotonic() + 2
        while monotonic() < deadline:
            if self.trace:
                # ptrace can report individual syscall stops before the group stop.
                stopped = len(marker.findall(self.trace.read_text())) > prior_stops
            else:
                state = Path(f"/proc/{pid}/status").read_text()
                stopped = re.search(r"^State:\s+T", state, re.M)
            if stopped:
                return
            sleep(0.01)
        raise TimeoutError(f"Worker {pid} did not stop")

    def close(self):
        self.process.stdin.close()
        try:
            self.process.wait(timeout=6)
        except subprocess.TimeoutExpired:
            os.killpg(self.process.pid, signal.SIGKILL)
            self.process.wait()
            raise
        finally:
            self.ready.close()
            self.process.stdout.close()
            self.diagnostics.seek(0)
            self.transcript.extend(["", "Process and thread IDs (--verbose)",
                                    self.diagnostics.read().strip()])
            self.diagnostics.close()
        assert self.process.returncode == 0, "\n".join(self.transcript)


def exercise_network(trace=None):
    session = Session(trace)
    try:
        root = session.create(10, -1)
        intermediate = session.create(11, 10)
        leaf = session.create(12, 11)
        removed = session.create(13, 10)
        sibling = session.create(14, 13)
        assert len({root, intermediate, leaf, removed, sibling}) == 5

        session.expect("Error: Already exists", "create 10")
        session.expect("Error: Parent not found", "create 90 91")
        session.expect("Error: Not found", "ping 91")
        session.expect("Error: Not found", "remove 91")
        session.expect("Error:91: Not found", "exec 91", "Hello", "H")
        session.expect("Error:10: Invalid search input", "exec 10", "hello world", "hello")
        session.expect("Ok:12: 0;7", "exec 12", "abracadabra", "abra")
        session.expect("Ok:12: 0;1;2", "exec 12", "aaaa", "aa")
        session.expect("Ok:12: -1", "exec 12", "A1a1", "11")
        session.expect("Ok:12: -1", "exec 12", "ab", "abc")

        session.signal(intermediate, "STOP")
        session.send("exec 12", "abracadabra", "abra")
        session.expect("Ok:14: 0;2", "exec 14", "abab", "ab")
        session.expect("Ok: 1", "ping 10")
        session.signal(intermediate, "CONT")
        session.expect("Ok:12: 0;7")
        session.signal(intermediate, "STOP")
        session.expect("Ok: 0", "ping 12")
        session.signal(intermediate, "CONT")
        session.expect("Ok: 1", "ping 12")

        session.expect("Ok", "remove 13")
        session.expect("Error: Not found", "ping 13")
        session.expect("Ok: 1", "ping 14")
        assert not Path(f"/proc/{removed}").exists()

        session.signal(intermediate, "KILL")
        session.expect("Ok: 0", "ping 11")
        session.expect("Ok: 0", "ping 12")
        session.expect("Error: Parent is unavailable", "create 91 12")
        session.expect("Error: Node is unavailable", "remove 11")
        session.expect("Error:12: Node is unavailable", "exec 12", "abc", "a")
        session.expect("Ok: 1", "ping 10")
        session.expect("Ok: 1", "ping 14")
        session.expect("Ok:14: 1;3", "exec 14", "ababa", "ba")
        new_node = session.create(15, 10)
        session.expect("Ok: 1", "ping 15")
        session.transcript.append("> Ctrl+D")
    finally:
        session.close()
    for pid in (root, intermediate, leaf, removed, sibling, new_node):
        assert not Path(f"/proc/{pid}").exists(), f"Worker {pid} survived EOF"
    return session.transcript


def exercise_eof():
    result = subprocess.run([CONTROLLER], input="create -2\r\nexec -2\r\nAaAa\r\nAa",
                            capture_output=True, text=True, timeout=6, check=True)
    created, reply = result.stdout.splitlines()
    assert re.fullmatch(r"Ok: [1-9][0-9]*", created), created
    assert reply == "Ok:-2: 0;2", result.stdout
    assert not Path(f"/proc/{created.removeprefix('Ok: ')}").exists()


def write_trace_excerpt(full_trace, excerpt):
    lines = full_trace.read_text().splitlines()
    selected = set()
    events = {
        r'execve\("[^"]*/build/controller"': 1,
        r'execve\("[^"]*/build/worker"': 2,
        r'\bbind\(.*sun_path="/tmp/os-labs-678': 3,
        r'\bconnect\(.*sun_path="/tmp/os-labs-678': 3,
        r'\bsignalfd4\(': 1,
        r'\bsendto\(.*abracadabraabra': 3,
        r'(?:\brecvfrom\(|recvfrom resumed>).*abracadabraabra': 3,
        r'\bsendto\(.*0;1;2': 3,
        r'\bkill\(\d+, SIGTERM\)': 1,
        r'\+\+\+ killed by SIGKILL \+\+\+': 4,
        r'\bwait4\(.*\) += [1-9][0-9]*$': 4,
        r'--- SIGCHLD .*si_status=SIGKILL': 1,
        r'\bunlink(?:at)?\(.*os-labs-678.*\) += 0$': 3,
    }
    for pattern, maximum in events.items():
        matches = [index for index, line in enumerate(lines) if re.search(pattern, line)]
        selected.update(matches[:maximum])
    excerpt.write_text("\n".join(lines[index] for index in sorted(selected)) + "\n")


def write_report_excerpt(full_trace, transcript, excerpt):
    trace = full_trace.read_text()
    lines = []
    for syscall in ("bind", "connect"):
        address = re.search(
            rf'^(\d+).*?\b{syscall}\(.*sun_path="([^"]+)".*\) += 0$', trace, re.M
        )
        if address:
            lines.append(f'{address[1]} {syscall}(..., AF_UNIX "{address[2]}", ...) = 0')
    for syscall in ("sendto", "recvfrom"):
        packet = re.search(
            rf'^(\d+).*?\b{syscall}(?:\(| resumed>).*?(abracadabraabra)".*? = (\d+)$',
            trace, re.M,
        )
        if packet:
            lines.append(f'{packet[1]} {syscall}(..., "...{packet[2]}", ...) = {packet[3]}')
    killed_pid = next(line.split()[3] for line in transcript if line.startswith("$ kill -9"))
    wait = re.search(rf'^(\d+).*?\b(wait4\(.*\) += {killed_pid})$', trace, re.M)
    if wait:
        lines.append(f"{wait[1]} {wait[2]}")
    assert lines, "No relevant system calls in the trace"
    excerpt.write_text("\n".join(lines) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--record", type=Path, help="directory for transcript and strace logs")
    args = parser.parse_args()
    if args.record is None:
        exercise_network()
        exercise_eof()
    else:
        args.record.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=args.record) as temporary:
            staging = Path(temporary)
            trace = staging / "strace.txt"
            transcript = exercise_network(trace)
            exercise_eof()
            (staging / "example.txt").write_text("\n".join(transcript) + "\n")
            write_trace_excerpt(trace, staging / "strace_short.txt")
            write_report_excerpt(trace, transcript, staging / "trace_excerpt.txt")
            for path in staging.iterdir():
                path.replace(args.record / path.name)
    print("OK: tree routing, overlapping matches, concurrent requests, remove, SIGKILL and EOF")


if __name__ == "__main__":
    main()
