#!/usr/bin/env python3
"""Example XDE Widget API client (creates both Desktop and Panelbar widgets over xde-widgets.sock)."""

import json
import os
import socket
import sys
import time

if __package__:
    from .widget_transport import WidgetWriter
else:
    from widget_transport import WidgetWriter


def get_widget_socket_path() -> str:
    if os.environ.get("XDE_WIDGETS_SOCKET"):
        return os.environ["XDE_WIDGETS_SOCKET"]
    runtime = os.environ.get("XDG_RUNTIME_DIR")
    if runtime:
        return os.path.join(runtime, "xde-widgets.sock")
    return "/tmp/xde-widgets.sock"


def read_cpu_sample():
    with open("/proc/stat", "r", encoding="utf-8") as f:
        parts = f.readline().split()
    vals = [int(x) for x in parts[1:]]
    idle = vals[3] + (vals[4] if len(vals) > 4 else 0)
    total = sum(vals)
    return idle, total


def read_mem_ratio() -> float:
    info = {}
    with open("/proc/meminfo", "r", encoding="utf-8") as f:
        for line in f:
            k, v = line.split(":", 1)
            info[k] = int(v.strip().split()[0])
    total = info.get("MemTotal", 1)
    avail = info.get("MemAvailable", total)
    return max(0.0, min(1.0, (total - avail) / float(total)))


def main() -> int:
    sock_path = get_widget_socket_path()
    sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    sock.connect(sock_path)
    sock.setblocking(False)
    writer = WidgetWriter(sock)

    desktop_widget = {
        "op": "create",
        "id": "demo-sysmon",
        "target": "desktop",
        "cols": 2,
        "rows": 2,
        "draggable": True,
        "persist": False,
        "root": {
            "type": "column",
            "gap": 8,
            "width": "grow",
            "height": "grow",
            "children": [
                {
                    "type": "row",
                    "gap": 6,
                    "width": "grow",
                    "children": [
                        {"type": "icon", "name": "utilities-system-monitor", "size": 18},
                        {"id": "clock_lbl", "type": "text", "text": time.strftime("%H:%M:%S"), "size": 15},
                        {"type": "spacer"},
                    ],
                },
                {"id": "cpu_lbl", "type": "text", "text": "CPU: 0%", "size": 12, "muted": True},
                {"id": "cpu_bar", "type": "progress", "value": 0.0, "height": 6, "width": "grow"},
                {"id": "mem_lbl", "type": "text", "text": "RAM: 0%", "size": 12, "muted": True},
                {"id": "mem_bar", "type": "progress", "value": 0.0, "height": 6, "width": "grow", "color": "#42a8b2"},
                {"type": "spacer"},
                {
                    "type": "row",
                    "gap": 8,
                    "width": "grow",
                    "children": [
                        {"id": "live_sw", "type": "switch", "text": "Live", "checked": True, "fontSize": 12},
                    ],
                },
                {
                    "type": "row",
                    "gap": 6,
                    "width": "grow",
                    "children": [
                        {"id": "btn_ping", "type": "button", "text": "Ping", "width": "grow"},
                    ],
                },
            ],
        },
    }

    panel_widget = {
        "op": "create",
        "id": "demo-panel-cpu",
        "target": "panelbar",
        "slot": "right",
        "order": 0,
        "persist": False,
        "root": {
            "type": "row",
            "gap": 6,
            "children": [
                {"type": "icon", "name": "utilities-system-monitor", "size": 14},
                {"id": "panel_cpu_txt", "type": "text", "text": "CPU 0%", "size": 12},
            ],
        },
        "popup": {
            "type": "column",
            "gap": 8,
            "width": 220,
            "children": [
                {"type": "text", "text": "System Monitor", "size": 14},
                {"id": "pop_cpu_txt", "type": "text", "text": "CPU: 0%", "size": 12, "muted": True},
                {"id": "pop_cpu_bar", "type": "progress", "value": 0.0, "height": 6, "width": "grow"},
                {"id": "pop_mem_txt", "type": "text", "text": "RAM: 0%", "size": 12, "muted": True},
                {"id": "pop_mem_bar", "type": "progress", "value": 0.0, "height": 6, "width": "grow", "color": "#42a8b2"},
                {"id": "pop_btn_reset", "type": "button", "text": "Refresh Now", "width": "grow"},
            ],
        },
    }

    live_enabled = True
    pings = 0
    prev_idle, prev_total = read_cpu_sample()
    buf = b""
    last_update = 0.0

    try:
        writer.send_json(desktop_widget)
        writer.send_json(panel_widget)
        while True:
            writer.flush()
            try:
                chunk = sock.recv(4096)
                if chunk == b"":
                    break
                buf += chunk
                while b"\n" in buf:
                    line, buf = buf.split(b"\n", 1)
                    if not line:
                        continue
                    msg = json.loads(line.decode("utf-8"))
                    print("RX:", msg, flush=True)
                    if msg.get("op") == "event":
                        ctrl = msg.get("control")
                        ev_name = msg.get("event")
                        if ctrl == "live_sw" and ev_name == "toggle":
                            live_enabled = bool(msg.get("value", True))
                        elif ctrl == "btn_ping" and ev_name == "click":
                            pings += 1
                            writer.send_json({
                                "op": "update",
                                "id": "demo-sysmon",
                                "patch": [{"id": "btn_ping", "text": f"Ping ({pings})"}],
                            })
                        elif ctrl == "pop_btn_reset" and ev_name == "click":
                            last_update = 0.0
                        elif ev_name == "removed" and msg.get("id") == "demo-sysmon":
                            print("Desktop widget removed by user", flush=True)
            except BlockingIOError:
                pass

            now = time.monotonic()
            if live_enabled and (now - last_update) >= 1.0:
                last_update = now
                idle, total = read_cpu_sample()
                d_idle = idle - prev_idle
                d_total = max(1, total - prev_total)
                prev_idle, prev_total = idle, total
                cpu_ratio = max(0.0, min(1.0, 1.0 - (d_idle / float(d_total))))
                mem_ratio = read_mem_ratio()
                cpu_pct = int(round(cpu_ratio * 100))
                mem_pct = int(round(mem_ratio * 100))

                writer.send_json({
                    "op": "update",
                    "id": "demo-sysmon",
                    "patch": [
                        {"id": "clock_lbl", "text": time.strftime("%H:%M:%S")},
                        {"id": "cpu_lbl", "text": f"CPU: {cpu_pct}%"},
                        {"id": "cpu_bar", "value": cpu_ratio},
                        {"id": "mem_lbl", "text": f"RAM: {mem_pct}%"},
                        {"id": "mem_bar", "value": mem_ratio},
                    ],
                })
                writer.send_json({
                    "op": "update",
                    "id": "demo-panel-cpu",
                    "patch": [
                        {"id": "panel_cpu_txt", "text": f"CPU {cpu_pct}%"},
                        {"id": "pop_cpu_txt", "text": f"CPU: {cpu_pct}%"},
                        {"id": "pop_cpu_bar", "value": cpu_ratio},
                        {"id": "pop_mem_txt", "text": f"RAM: {mem_pct}%"},
                        {"id": "pop_mem_bar", "value": mem_ratio},
                    ],
                })

            time.sleep(0.05)
    except KeyboardInterrupt:
        pass
    except (OSError, BufferError) as error:
        print(f"Widget connection failed: {error}", file=sys.stderr)
        return 1
    finally:
        sock.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
