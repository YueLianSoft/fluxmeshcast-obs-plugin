"""Run on Windows x64 with OBS and FluxMeshCast closed. No OBS profile or sources loaded."""
import argparse
import ctypes as c
import csv
import os
from pathlib import Path
import time
import uuid

P = c.c_void_p
U = c.c_uint32
Q = c.c_uint64
kernel = c.WinDLL("kernel32", use_last_error=True)
kernel.GetTickCount64.restype = Q
kernel.OpenFileMappingW.restype = P
kernel.MapViewOfFile.restype = P
kernel.GetCurrentProcess.restype = P
process = P(kernel.GetCurrentProcess())


class Video(c.Structure):
    _fields_ = [("module", c.c_char_p)] + [(k, U) for k in
        "fps den width height out_width out_height format adapter gpu cs range scale".split()]


def mapping(name, size):
    handle = kernel.OpenFileMappingW(2, False, "Local\\FluxMeshCast.Obs" + name + ".v1")
    if not handle:
        raise c.WinError(c.get_last_error())
    address = kernel.MapViewOfFile(P(handle), 2, 0, 0, size)
    kernel.CloseHandle(P(handle))
    if not address:
        raise c.WinError(c.get_last_error())
    return address


def method(obj, index, *args):
    table = c.cast(obj, c.POINTER(c.POINTER(P))).contents
    return c.WINFUNCTYPE(c.c_long, P, *args)(table[index])


def adapter():
    # DXGI factory -> adapter 0 -> IDXGIAdapter3, for this process only.
    factory, base, gpu = P(), P(), P()
    factory_id = uuid.UUID("7b7166ec-21c7-44ae-b21a-c9ae321ae369").bytes_le
    gpu_id = uuid.UUID("645967A4-1392-4310-A798-8053CE3E93FD").bytes_le
    if c.WinDLL("dxgi").CreateDXGIFactory(factory_id, c.byref(factory)) != 0:
        raise RuntimeError("DXGI factory")
    if method(factory, 7, U, P)(factory, 0, c.byref(base)) != 0:
        raise RuntimeError("DXGI adapter")
    if method(base, 0, P, P)(base, gpu_id, c.byref(gpu)) != 0:
        raise RuntimeError("IDXGIAdapter3")
    method(base, 2)(base)
    method(factory, 2)(factory)
    return gpu


def metrics(gpu):
    memory = (Q * 10)()
    handles = U()
    info = (Q * 4)()
    if not kernel.K32GetProcessMemoryInfo(process, memory, c.sizeof(memory)):
        raise c.WinError()
    if not kernel.GetProcessHandleCount(process, c.byref(handles)):
        raise c.WinError()
    if method(gpu, 14, U, U, P)(gpu, 0, 0, info) != 0:
        raise RuntimeError("QueryVideoMemoryInfo")
    return memory[9], memory[2], handles.value, info[1]


def exercise(seconds, report):
    v = mapping("Video", 88)
    a = mapping("Audio", 65568)
    if U.from_address(v + 12).value != os.getpid():
        raise RuntimeError("Another OBS instance owns the channel")
    gpu = adapter()
    started = time.monotonic()
    last_sample = -1
    old_video = old_audio = 0
    failures = 0
    with report.open("w", newline="") as stream:
        rows = csv.writer(stream)
        rows.writerow("second phase private working_set handles local_gpu video audio state".split())
        while True:
            elapsed = time.monotonic() - started
            if elapsed >= seconds:
                break
            second = int(elapsed)
            phase = second % 60
            video = 10 <= phase < 40
            audio = 20 <= phase < 50
            now = kernel.GetTickCount64()
            if video:
                Q.from_address(v + 80).value = now
            if audio:
                Q.from_address(a + 8).value = now
            if second != last_sample:
                last_sample = second
                frames = Q.from_address(v + 64).value >> 2
                samples = Q.from_address(a + 24).value
                state = U.from_address(v + 16).value
                row = (second, phase, *metrics(gpu), frames, samples, state)
                rows.writerow(row)
                stream.flush()
                if phase % 10 == 5:
                    print(row, flush=True)
                if phase % 10 >= 5 and (
                    (frames > old_video) != video or (samples > old_audio) != audio
                    or state != int(video)
                    or now - Q.from_address(v + 72).value > 2000
                    or now - Q.from_address(a).value > 2000
                ):
                    print("FAIL", row, flush=True)
                    failures += 1
                old_video, old_audio = frames, samples
            time.sleep(0.02)
    method(gpu, 2)(gpu)
    kernel.UnmapViewOfFile(P(a))
    kernel.UnmapViewOfFile(P(v))
    print("checks failed:", failures, flush=True)
    return int(failures != 0)


def baseline(seconds, report):
    # Same empty scene and Windows counters, without loading the plugin.
    gpu = adapter()
    started = time.monotonic()
    with report.open("w", newline="") as stream:
        rows = csv.writer(stream)
        rows.writerow("second private working_set handles local_gpu".split())
        for second in range(seconds):
            rows.writerow((second, *metrics(gpu)))
            stream.flush()
            time.sleep(max(0, started + second + 1 - time.monotonic()))
    method(gpu, 2)(gpu)
    return 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("obs_root", type=Path)
    parser.add_argument("plugin", type=Path)
    parser.add_argument("report", type=Path)
    parser.add_argument("--seconds", type=int, default=1800)
    parser.add_argument("--baseline", action="store_true", help="no plugin, resource counters only")
    args = parser.parse_args()
    plugin = args.plugin.resolve()
    report = args.report.resolve()
    root = args.obs_root.resolve()
    os.chdir(root / "bin/64bit")
    with os.add_dll_directory(os.getcwd()):
        obs = c.CDLL(str(Path.cwd() / "obs.dll"))
        obs.obs_startup.restype = c.c_bool
        obs.obs_reset_audio.restype = c.c_bool
        obs.obs_init_module.restype = c.c_bool
        if not obs.obs_startup(b"en-US", None, None):
            raise RuntimeError("OBS startup")
        try:
            obs.obs_add_data_path(str(root / "data/libobs").encode())
            if not obs.obs_reset_audio((U * 2)(48000, 2)):
                raise RuntimeError("OBS audio")
            video = Video(b"libobs-d3d11", 60, 1, 1920, 1080, 1920, 1080, 2, 0, 1, 2, 1, 1)
            if obs.obs_reset_video(c.byref(video)) != 0:
                raise RuntimeError("OBS video")
            if args.baseline:
                time.sleep(2)
                return baseline(args.seconds, report)
            module = P()
            if obs.obs_open_module(c.byref(module), plugin.as_posix().encode(), b".") != 0:
                raise RuntimeError("OBS module")
            if not obs.obs_init_module(module):
                raise RuntimeError("OBS module init")
            time.sleep(2)
            return exercise(args.seconds, report)
        finally:
            obs.obs_shutdown()


if __name__ == "__main__":
    raise SystemExit(main())
