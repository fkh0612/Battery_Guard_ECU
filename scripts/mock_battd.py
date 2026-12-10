#!/usr/bin/env python3
"""Mock battd Unix socket server for testing battui over /run/battmon.sock."""

import json
import math
import os
import socket
import time

SOCK_PATH = os.environ.get("BATTMON_SOCK", "/tmp/battmon.sock")


def main():
    if os.path.exists(SOCK_PATH):
        os.unlink(SOCK_PATH)

    srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    srv.bind(SOCK_PATH)
    srv.listen(4)
    srv.settimeout(0.5)
    print(f"mock_battd listening on {SOCK_PATH}")

    clients = []
    seq = 0
    t0 = time.monotonic()

    try:
        while True:
            try:
                conn, _ = srv.accept()
                conn.setblocking(False)
                clients.append(conn)
                print("battui connected")
            except socket.timeout:
                pass

            t = time.monotonic() - t0
            phase = t % 20.0
            seq += 1

            status = "DISCHARGING"
            motion = "PARKED"
            relay = 1
            ign_on = 0
            voltage = 12.62 + 0.05 * math.sin(t * 1.4)
            current = -1.75 + 0.08 * math.cos(t)
            soc = 80
            accel = 1.01
            events = [{"ts": time.strftime("%H:%M:%S"), "type": "BOOT", "val": 12620}]

            if 6.0 <= phase < 9.0:
                status = "WEAK"
                voltage = 9.20 + 0.1 * math.sin(t * 6.0)
                current = -5.10
                events.insert(0, {"ts": time.strftime("%H:%M:%S"), "type": "WEAK", "val": 9200})
            elif 9.0 <= phase < 14.0:
                status = "CUTOFF"
                motion = "CRASH" if phase < 11.5 else "PARKED"
                accel = 3.45 if phase < 11.5 else 1.00
                voltage = 11.68
                current = 0.0
                relay = 0
                soc = 18
                events.insert(0, {"ts": time.strftime("%H:%M:%S"), "type": "CRASH", "val": 345})
            elif 14.0 <= phase:
                status = "CHARGING"
                motion = "DRIVING"
                voltage = 13.88
                current = 2.60
                ign_on = 1
                soc = 92

            payload = json.dumps({
                "ts": int(time.time()),
                "seq": seq,
                "voltage_v": round(voltage, 2),
                "raw_voltage_v": round(voltage + 0.01, 2),
                "current_a": round(current, 2),
                "power_w": round(abs(voltage * current), 2),
                "soc": soc,
                "board_temp_c": round(33.5 + 1.2 * math.sin(t * 0.2), 1),
                "motion": motion,
                "accel_g": accel,
                "status": status,
                "relay": relay,
                "ign_on": ign_on,
                "can_state": "ERROR-ACTIVE",
                "can_tx": seq // 10,
                "can_rx": seq // 25,
                "events": 0,
                "irq_count": 1 if phase >= 9.0 else 0,
                "recent_events": events[:3],
            }) + "\n"

            alive = []
            for c in clients:
                try:
                    c.sendall(payload.encode())
                    alive.append(c)
                except OSError:
                    c.close()
            clients = alive
            time.sleep(0.1)
    except KeyboardInterrupt:
        pass
    finally:
        for c in clients:
            c.close()
        srv.close()
        if os.path.exists(SOCK_PATH):
            os.unlink(SOCK_PATH)


if __name__ == "__main__":
    main()
