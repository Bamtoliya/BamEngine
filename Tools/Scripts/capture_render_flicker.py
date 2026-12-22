"""Low-overhead display-side flicker evidence recorder (Windows/Pillow).

Captures only an explicitly selected rectangle within the BamEngine Editor client
area; the PID is taken from the live project's editor bridge. This is a display
sampler, not GPU readback. A zero-event or duplicated capture is not proof of a fix.
"""
import argparse
import csv
import json
import time
from datetime import datetime, timezone
from pathlib import Path

from PIL import Image, ImageChops, ImageGrab, ImageStat


def measure(previous, current):
    gray = current.convert("L")
    mean = ImageStat.Stat(gray).mean[0] / 255.0
    if previous is None:
        return gray, mean, None
    difference = ImageChops.difference(previous, gray)
    return gray, mean, ImageStat.Stat(difference).mean[0] / 255.0


def self_test():
    black = Image.new("RGB", (4, 4), (0, 0, 0))
    white = Image.new("RGB", (4, 4), (255, 255, 255))
    gray, mean, delta = measure(None, black)
    assert mean == 0.0 and delta is None
    _, mean, delta = measure(gray, black)
    assert mean == 0.0 and delta == 0.0
    _, mean, delta = measure(gray, white)
    assert mean == 1.0 and delta == 1.0
    half = black.copy()
    half.paste(white.crop((0, 0, 2, 4)), (0, 0))
    _, mean, delta = measure(gray, half)
    assert mean == 0.5 and delta == 0.5
    print("Synthetic measurement checks passed (identical, full, half-frame).")


def editor_window(pid):
    import ctypes
    from ctypes import wintypes as w
    user32 = ctypes.windll.user32
    try:
        user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    except AttributeError:
        user32.SetProcessDPIAware()
    user32.WindowFromPoint.argtypes = [w.POINT]
    user32.WindowFromPoint.restype = w.HWND
    windows = []

    @ctypes.WINFUNCTYPE(ctypes.c_bool, w.HWND, w.LPARAM)
    def visit(hwnd, _):
        process = w.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(process))
        if process.value == pid and user32.IsWindowVisible(hwnd) and not user32.IsIconic(hwnd):
            title = ctypes.create_unicode_buffer(512)
            user32.GetWindowTextW(hwnd, title, 512)
            if title.value.startswith("BamEngine Editor"):
                windows.append(hwnd)
        return True

    user32.EnumWindows(visit, 0)
    if len(windows) != 1:
        raise RuntimeError(f"Expected exactly one visible BamEngine Editor window, found {len(windows)}.")
    hwnd = windows[0]
    rect, origin = w.RECT(), w.POINT(0, 0)
    if not user32.GetClientRect(hwnd, ctypes.byref(rect)) or not user32.ClientToScreen(hwnd, ctypes.byref(origin)):
        raise RuntimeError("Unable to read Editor client bounds.")

    def editor_visible_at(x, y):
        point_window = user32.WindowFromPoint(w.POINT(x, y))
        process = w.DWORD()
        user32.GetWindowThreadProcessId(point_window, ctypes.byref(process))
        return process.value == pid

    def client_unchanged():
        now_rect, now_origin = w.RECT(), w.POINT(0, 0)
        return (not user32.IsIconic(hwnd) and user32.GetClientRect(hwnd, ctypes.byref(now_rect))
                and user32.ClientToScreen(hwnd, ctypes.byref(now_origin))
                and (now_rect.right, now_rect.bottom, now_origin.x, now_origin.y)
                == (rect.right, rect.bottom, origin.x, origin.y))

    return (origin.x, origin.y, rect.right, rect.bottom), editor_visible_at, client_unchanged


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--project", type=Path, help="Project root with .bam/editor-bridge.json")
    parser.add_argument("--pid", type=int, help="Editor PID; optional when the project bridge is enabled.")
    parser.add_argument("--list-window", action="store_true")
    parser.add_argument("--region", nargs=4, type=int, metavar=("LEFT", "TOP", "RIGHT", "BOTTOM"),
                        help="Physical pixel rectangle relative to Editor client top-left; select viewport only.")
    parser.add_argument("--duration", type=float, default=30.0)
    parser.add_argument("--threshold", type=float, default=0.01)
    parser.add_argument("--max-events", type=int, default=24)
    parser.add_argument("--label", default="normal", help="Experiment setting e.g. shadow-off or lighting-debug-1")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return
    if args.project is None or args.duration <= 0 or not 0 < args.threshold <= 1 or args.max_events < 0:
        parser.error("Use --project and positive duration/threshold and nonnegative --max-events.")
    root = args.project.resolve(strict=True)
    if args.pid is None:
        bridge_file = root / ".bam/editor-bridge.json"
        if not bridge_file.exists():
            parser.error("Editor bridge is not active. Enable it or supply --pid from Get-Process Editor.")
        bridge = json.loads(bridge_file.read_text(encoding="utf-8-sig"))
        pid = int(bridge["pid"])
    else:
        pid = args.pid
    bounds, visible_at, unchanged = editor_window(pid)
    x, y, width, height = bounds
    print(f"Editor PID={pid}, screen origin=({x},{y}), client width={width}, height={height}", flush=True)
    if args.list_window:
        return
    if not args.region:
        parser.error("Specify --region LEFT TOP RIGHT BOTTOM relative to the client area.")
    l, t, r, b = args.region
    if not (0 <= l < r <= width and 0 <= t < b <= height and r-l >= 16 and b-t >= 16):
        parser.error("Region must be within Editor client bounds and at least 16x16.")
    box = (x+l, y+t, x+r, y+b)
    points = [(x+l+int((r-l-1)*u/4), y+t+int((b-t-1)*v/4))
              for u in range(5) for v in range(5)]

    def safe_to_capture():
        return unchanged() and all(visible_at(px, py) for px, py in points)

    if not safe_to_capture():
        raise RuntimeError("Editor viewport is obscured or was moved. No capture taken.")
    output = root / ".bam" / "FlickerCaptures" / datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S_%fZ")
    output.mkdir(parents=True, exist_ok=False)
    size = (640, max(1, round(640 * (b-t) / (r-l))))
    metadata = {"pid":pid, "region_client":args.region, "region_screen":box, "sample_size":size,
                "threshold":args.threshold, "label":args.label,
                "note":"Display sampling only; motion, occlusion, sampling rate and duplicate frames affect interpretation."}
    (output/"capture.json").write_text(json.dumps(metadata, ensure_ascii=False, indent=2), encoding="utf-8")
    previous = previous_image = None
    frame = events = duplicates = 0
    peak = 0.0
    interrupted = False
    start = time.perf_counter()
    with (output/"samples.csv").open("w", encoding="utf-8", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(("sample","elapsed_s","utc","mean_luma","mad","exceeds_threshold"))
        while time.perf_counter() - start < args.duration:
            if not safe_to_capture():
                interrupted = True
                break
            image = ImageGrab.grab(bbox=box, all_screens=True).convert("RGB").resize(size, Image.Resampling.BILINEAR)
            if not safe_to_capture():
                interrupted = True
                break  # Do not retain a sample after loss of window ownership.
            stamp = datetime.now(timezone.utc).isoformat()
            gray, mean, delta = measure(previous, image)
            event = delta is not None and delta > args.threshold
            writer.writerow((frame, f"{time.perf_counter()-start:.6f}", stamp, f"{mean:.8f}",
                             "" if delta is None else f"{delta:.8f}", int(event)))
            if delta is not None:
                duplicates += int(delta == 0.0)
            if event:
                events += 1
                if events <= args.max_events:
                    previous_image.save(output/f"event_{events:03d}_before.png")
                    image.save(output/f"event_{events:03d}_after.png")
            if delta is not None and delta > peak:
                peak = delta
                previous_image.save(output/"peak_before.png")
                image.save(output/"peak_after.png")
            previous, previous_image = gray, image
            frame += 1
            time.sleep(0.015)
    summary = {"samples":frame, "elapsed_s":time.perf_counter()-start, "events":events,
               "duplicate_samples":duplicates, "peak_mad":peak, "interrupted":interrupted}
    (output/"summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print(json.dumps(summary), flush=True)
    print(f"Evidence: {output}")
    if interrupted:
        print("Stopped because Editor moved or was obscured; only verified samples kept.")
    print("No-event results alone are not a fix verdict; compare against a reproducing baseline.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError) as error:
        raise SystemExit(f"Capture stopped: {error}") from None

