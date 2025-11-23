import cv2
import numpy as np
import math
import sys
import os
import socket
import struct
import json
import time

# Helper to get an absolute resource path... (Giữ nguyên)
def get_resource_path(relative_path):
    if getattr(sys, 'frozen', False) and hasattr(sys, '_MEIPASS'):
        base_path = os.path.dirname(sys.executable)
    else:
        base_path = os.path.abspath(".")
    return os.path.join(base_path, relative_path)

server_mode = True

def recv_all(conn, length):
    data = b''
    while len(data) < length:
        more = conn.recv(length - len(data))
        if not more:
            return None
        data += more
    return data


def run_server(host='127.0.0.1', port=5001):
    # === CÁC THAM SỐ TINH CHỈNH ===
    FRAME_WIDTH = 840
    FRAME_HEIGHT = 680
    VACH_NGANG = False
    COUNT_LINE_X = int(5 * FRAME_WIDTH / 6)
    COUNT_LINE_Y = int(5 * FRAME_WIDTH / 6)

    # 1. THAM SỐ THRESHOLD & DIỆN TÍCH
    ADAPTIVE_BLOCK_SIZE = 15
    ADAPTIVE_C = 7
    MIN_AREA = 100
    MAX_AREA = 10000

    # 2. THAM SỐ LOGIC ĐẾM
    # 3. THAM SỐ TRACKING
    MAX_DIST = 200

    total_count = 0
    next_track_id = 0
    tracked_blobs = {}
    counted_ids = set()
    count_popups = []

    print(f"Starting frame server on {host}:{port}")
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        s.bind((host, port))
        s.listen(1)
    except Exception as e:
        print(f"Failed to bind/listen on {host}:{port}: {e}")
        return

    try:
        conn, addr = s.accept()
        with conn:
            print('Connected by', addr)
            # create a UDP socket to broadcast per-frame JSON to UI listener
            try:
                udp_sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            except Exception:
                udp_sock = None
            frame_id = 0
            try:
                while True:
                    hdr = recv_all(conn, 4)
                    if not hdr:
                        print('Client disconnected')
                        break
                    (length,) = struct.unpack('!I', hdr)
                    data = recv_all(conn, length)
                    if data is None:
                        print('Incomplete frame data')
                        break

                    arr = np.frombuffer(data, dtype=np.uint8)
                    frame = cv2.imdecode(arr, cv2.IMREAD_COLOR)
                    if frame is None:
                        print('Failed to decode image')
                        continue

                    frame_id += 1

                    # preprocess
                    frame = cv2.resize(frame, (FRAME_WIDTH, FRAME_HEIGHT))
                    display_frame = frame.copy()
                    gray = cv2.cvtColor(frame, cv2.COLOR_BGR2GRAY)
                    blur = cv2.GaussianBlur(gray, (5, 5), 0)

                    thresh = cv2.adaptiveThreshold(
                        blur,
                        255,
                        cv2.ADAPTIVE_THRESH_MEAN_C,
                        cv2.THRESH_BINARY_INV,
                        ADAPTIVE_BLOCK_SIZE,
                        ADAPTIVE_C,
                    )

                    kernel = np.ones((3, 3), np.uint8)
                    mask_open = cv2.morphologyEx(thresh, cv2.MORPH_OPEN, kernel, iterations=2)
                    mask_final = cv2.morphologyEx(mask_open, cv2.MORPH_CLOSE, kernel, iterations=1)

                    contours, _ = cv2.findContours(mask_final, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)

                    current_blobs = []
                    for cnt in contours:
                        area = cv2.contourArea(cnt)
                        if MIN_AREA < area < MAX_AREA:
                            M = cv2.moments(cnt)
                            if M['m00'] != 0:
                                cx = int(M['m10'] / M['m00'])
                                cy = int(M['m01'] / M['m00'])
                                current_blobs.append((cx, cy))
                                (x, y, w, h) = cv2.boundingRect(cnt)
                                cv2.rectangle(display_frame, (x, y), (x + w, y + h), (0, 255, 0), 2)

                    new_tracked_blobs = {}
                    new_count_this_frame = 0
                    for (cx, cy) in current_blobs:
                        min_dist = MAX_DIST
                        best_id = None
                        for track_id, (prev_cx, prev_cy) in tracked_blobs.items():
                            dist = math.dist((cx, cy), (prev_cx, prev_cy))
                            if dist < min_dist:
                                min_dist = dist
                                best_id = track_id

                        if best_id is not None:
                            new_tracked_blobs[best_id] = (cx, cy)

                            if VACH_NGANG:
                                prev_y = tracked_blobs[best_id][1]
                                if prev_y < COUNT_LINE_Y <= cy and best_id not in counted_ids:
                                    total_count += 1
                                    counted_ids.add(best_id)
                                    new_count_this_frame += 1
                                    cv2.circle(display_frame, (cx, cy), 10, (0, 0, 255), 2)
                                    count_popups.append(("+1", (cx, cy - 15), 10))
                            else:
                                prev_x = tracked_blobs[best_id][0]
                                if prev_x < COUNT_LINE_X <= cx and best_id not in counted_ids:
                                    total_count += 1
                                    counted_ids.add(best_id)
                                    new_count_this_frame += 1
                                    cv2.circle(display_frame, (cx, cy), 10, (0, 0, 255), 2)
                                    count_popups.append(("+1", (cx, cy - 15), 10))

                            if best_id in tracked_blobs:
                                del tracked_blobs[best_id]
                        else:
                            new_tracked_blobs[next_track_id] = (cx, cy)
                            next_track_id += 1

                    tracked_blobs = new_tracked_blobs.copy()

                    # prepare reply
                    reply = {"frame_id": frame_id, "num": new_count_this_frame, "total": total_count}
                    # Print the reply JSON to backend terminal (stdout)
                    try:
                        print(json.dumps(reply))
                        sys.stdout.flush()
                    except Exception:
                        pass
                    msg = json.dumps(reply).encode('utf-8') + b"\n"
                    try:
                        conn.sendall(msg)
                    except BrokenPipeError:
                        print('Client disconnected while sending')
                        break
                    # also send UDP datagram to localhost:6001 for UI
                    try:
                        if udp_sock:
                            payload = json.dumps(reply).encode('utf-8')
                            udp_sock.sendto(payload, ('127.0.0.1', 6001))
                            # debug print so user can see UDP sends
                            print(f"UDP -> 127.0.0.1:6001: {payload}")
                            sys.stdout.flush()
                    except Exception as e:
                        print('UDP send error:', e)

            except Exception as e:
                print('Server error:', e)
                import traceback
                traceback.print_exc()
            finally:
                try:
                    conn.close()
                except Exception:
                    pass
    finally:
        try:
            s.close()
        except Exception:
            pass
    print('Server stopped')


if __name__ == '__main__':
    try:
        run_server()
    except Exception as e:
        print('Fatal error running server:', e)
        import traceback
        traceback.print_exc()
        sys.exit(1)