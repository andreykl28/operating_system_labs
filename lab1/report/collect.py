import os
import re
import subprocess
from collections import Counter
from pathlib import Path
from tempfile import TemporaryDirectory


GROUPS = (
    ("Process and runtime", "execve exit exit_group arch_prctl set_tid_address set_robust_list rseq prlimit64 getrandom"),
    ("Virtual memory", "brk mmap mprotect munmap mremap madvise"),
    ("Files and I/O", "access faccessat faccessat2 open openat openat2 newfstatat stat fstat statx lseek read readv pread64 write writev close fadvise64 ioctl dup fcntl"),
)


def describe_profile(trace):
    counts = Counter(re.findall(r"^([a-zA-Z0-9_]+)\(", trace, re.MULTILINE))
    errors = len(re.findall(r"=\s+-1\s+\w+", trace))
    lines = [f"System calls: {sum(counts.values())}. Error returns: {errors}."]
    for label, names in GROUPS:
        group = [(name, counts.pop(name)) for name in names.split() if name in counts]
        lines.extend(format_group(label, group))
    if counts:
        lines.extend(format_group("Other", sorted(counts.items())))
    return "\n".join(lines) + "\n"


def format_group(label, group):
    return [
        f"{label} ({sum(count for _, count in group)})",
        "  " + ", ".join(f"{name}={count}" for name, count in group),
    ]


def select_calls(trace):
    return [
        line
        for line in trace.splitlines()
        if line.startswith(("execve(", "write(1", "exit_group("))
        or (line.startswith("openat(") and "libc.so." in line and " = -1 " not in line)
        or (line.startswith(("openat(", "read(", "close(")) and "demo.txt" in line)
    ]


def main():
    report = Path(__file__).resolve().parent
    with TemporaryDirectory(prefix="os-lab1-", dir=report) as temporary:
        work = Path(temporary)
        source = work / "demo.txt"
        source.write_text("one\ntwo\nthree\n")
        trace_file = work / "strace.txt"
        result = subprocess.run(
            ["strace", "-qq", "-yy", "-s", "100", "-o", str(trace_file),
             "wc", "-l", source.name],
            cwd=work, env={**os.environ, "LC_ALL": "C"},
            check=True, stdout=subprocess.PIPE, text=True,
        )
        trace = trace_file.read_text()
        excerpt = [line.replace(f"<{work}>", "").replace(f"{work}/", "")
                   for line in select_calls(trace)]
        for syscall in ("openat(", "read(", "write(1", "exit_group("):
            if not any(line.startswith(syscall) for line in excerpt):
                raise RuntimeError(f"No {syscall} event in the trace")
        if result.stdout.split() != ["3", source.name]:
            raise RuntimeError(f"Unexpected wc output: {result.stdout!r}")

        (work / "example.txt").write_text("$ wc -l demo.txt\n" + result.stdout)
        (work / "strace_short.txt").write_text("\n".join(excerpt) + "\n")
        (work / "profile.txt").write_text(describe_profile(trace))
        for name in ("example.txt", "strace.txt", "strace_short.txt", "profile.txt"):
            (work / name).replace(report / name)


if __name__ == "__main__":
    main()
