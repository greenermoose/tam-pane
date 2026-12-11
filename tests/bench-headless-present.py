#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import time


def cpu_ms(pid):
    fields = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
    return (int(fields[11]) + int(fields[12])) * 1000 / os.sysconf("SC_CLK_TCK")


def run(compositor, client):
    with tempfile.TemporaryDirectory(prefix="tam-pane-present-") as directory:
        runtime = Path(directory)
        env = os.environ.copy()
        for key in ("WAYLAND_DISPLAY", "WAYLAND_SOCKET", "DISPLAY", "TAM_PANE_SOCKET"):
            env.pop(key, None)
        env.update(XDG_RUNTIME_DIR=directory, XDG_STATE_HOME=directory,
                   XDG_CONFIG_HOME=str(runtime / "config"), WLR_BACKENDS="headless",
                   WLR_HEADLESS_OUTPUTS="1")
        with (runtime / "server.log").open("w+") as log:
            server = subprocess.Popen([compositor], env=env, stdout=log,
                                      stderr=subprocess.STDOUT)
            try:
                for _ in range(200):
                    sockets = [path for path in runtime.glob("wayland-*") if path.is_socket()]
                    if len(sockets) == 1 and (runtime / "tam-pane" / f"{sockets[0].name}.sock").is_socket():
                        break
                    if server.poll() is not None:
                        raise RuntimeError("compositor exited before listening")
                    time.sleep(0.05)
                else:
                    raise RuntimeError("compositor did not open its socket")
                env["WAYLAND_DISPLAY"] = sockets[0].name
                print(f"{compositor}", flush=True)
                for workload in ("shm", "subsurface"):
                    start = cpu_ms(server.pid)
                    subprocess.run([client, workload], env=env, check=True, timeout=30)
                    print(f"  compositor CPU {cpu_ms(server.pid) - start:.1f} ms "
                          "over 330 frames plus client setup", flush=True)
            except (RuntimeError, subprocess.SubprocessError):
                log.seek(0)
                print(log.read(), end="", flush=True)
                raise
            finally:
                server.terminate()
                try:
                    server.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    server.kill()
                    server.wait()
            if server.returncode != 0:
                raise RuntimeError(f"compositor exited with status {server.returncode}")


def main():
    parser = argparse.ArgumentParser(description="Compare headless compositor presentation")
    parser.add_argument("compositors", nargs="+", type=Path)
    parser.add_argument("--client", type=Path, default=Path("build/tests/bench_present"))
    args = parser.parse_args()
    for compositor in args.compositors:
        run(compositor.resolve(), args.client.resolve())


if __name__ == "__main__":
    main()
