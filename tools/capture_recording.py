"""Receive one microphone recording over UART or USB and save a WAV file."""

import argparse
import io
import re
import struct
import time
import wave

import serial


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", default="COM3")
    parser.add_argument("--tone-test", action="store_true", help="Play three tones while recording")
    parser.add_argument("--output", default="microphone-test.wav")
    args = parser.parse_args()

    port = serial.Serial(baudrate=115200, timeout=1)
    port.port = args.port
    port.dtr = False
    port.rts = False
    port.open()
    deadline = time.monotonic() + 10
    state = "waiting"
    digits = bytearray()
    try:
        port.reset_input_buffer()
        reader = port
        port.write(b"T" if args.tone_test else b"R")
        print("Requested recording. No button press needed.", flush=True)
        while time.monotonic() < deadline:
            line = reader.readline()
            if b"Face: eyes" in line:
                print(line.decode(errors="replace").strip(), flush=True)
            if b"RECORD_ERROR" in line:
                raise RuntimeError(line.decode(errors="replace"))
            if b"RECORD_START" in line:
                deadline = time.monotonic() + 90
                state = "recording"
                print("Recording for 5 seconds.", flush=True)
            elif b"RECORD_DATA" in line and state == "recording":
                state = "data"
                reader = io.BufferedReader(port, buffer_size=1024)
                print("Receiving audio data.", flush=True)
            elif b"RECORD_END" in line and state == "data":
                break
            elif state == "data" and line.startswith(b"PCM:"):
                stripped = line[4:].strip()
                if not re.fullmatch(rb"[0-9a-f]{256}", stripped):
                    raise ValueError("Unexpected data in recording")
                digits.extend(stripped)
        else:
            raise TimeoutError("Recording did not complete")
    finally:
        port.close()

    if len(digits) != 80000 * 4:
        raise ValueError(f"Expected 80000 samples, got {len(digits) // 4}")
    pcm = bytearray()
    for i in range(0, len(digits), 4):
        pcm.extend(struct.pack("<H", int(digits[i:i + 4], 16)))
    with wave.open(args.output, "wb") as output:
        output.setnchannels(1)
        output.setsampwidth(2)
        output.setframerate(16000)
        output.writeframes(pcm)
    print(f"Saved {args.output}", flush=True)


if __name__ == "__main__":
    main()
