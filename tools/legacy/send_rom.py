import serial
import time
from pathlib import Path

PORT = "/dev/ttyUSB0"
BAUD = 115200
CHUNK_SIZE = 128
ROM = Path("~/Downloads/game.gb").expanduser()

data = ROM.read_bytes()
print(f"ROM size: {len(data):,} bytes")

ser = serial.Serial(PORT, BAUD, timeout=5)
time.sleep(3)

def read_line():
    return ser.readline().decode(errors="replace").strip()

# Handshake
print("Waiting for ESP32...")
while True:
    line = read_line()
    if line:
        print("ESP32:", line)
    if line == "READY":
        ser.write(b"START\n")
        break
    if line == "SPIFFS_ERROR":
        raise RuntimeError("SPIFFS failed")

# Wait for size prompt
while True:
    line = read_line()
    if line:
        print("ESP32:", line)
    if line == "WAIT_SIZE":
        break

# Send file size
ser.write(f"{len(data)}\n".encode())

# Chunk transfer with acknowledgement
sent = 0
chunk_number = 0

print("Starting acknowledged transfer...")

while sent < len(data):
    chunk = data[sent:sent + CHUNK_SIZE]
    ser.write(chunk)

    # Wait for matching ACK
    while True:
        line = read_line()

        if not line:
            continue

        if line.startswith("ACK:"):
            ack = int(line.split(":")[1])
            if ack == chunk_number:
                break
        elif line in ("TIMEOUT", "WRITE_ERROR", "FILE_ERROR"):
            raise RuntimeError(f"ESP32 error: {line}")

    sent += len(chunk)
    chunk_number += 1

    if chunk_number % 32 == 0 or sent == len(data):
        percent = sent * 100 / len(data)
        print(f"\rProgress: {percent:.1f}% ({sent:,}/{len(data):,})", end="", flush=True)

print("\nTransfer complete. Checking stored ROM...")

while True:
    line = read_line()
    if line:
        print("ESP32:", line)
    if line.startswith("STORED:"):
        stored = int(line.split(":")[1])
        break

ser.close()

if stored != len(data):
    raise RuntimeError(f"Size mismatch! Expected {len(data)}, got {stored}")

print("SUCCESS: ROM stored and size verified!")
