#!/usr/bin/env python3
"""Send one AT command through a host serial device; restore its tty settings."""
import argparse
import os
import select
import termios
import time


def main():
    parser = argparse.ArgumentParser(description="通过主机串口发送一次 AT 命令；默认发送 AT。")
    parser.add_argument("port", help="例如 /dev/ttyUSB2")
    parser.add_argument("baud", nargs="?", type=int, choices=(9600, 38400, 57600, 115200), default=115200)
    parser.add_argument("command", nargs="?", default="AT", help="AT 命令；会实际发送给设备")
    parser.add_argument("wait", nargs="?", type=float, default=2.0, help="最长等待秒数")
    args = parser.parse_args()
    if args.wait <= 0 or not args.command or any(c in args.command for c in "\r\n\x00"):
        parser.error("等待时间必须大于零，命令不能为空且不能包含换行或 NUL")
    speed = {9600: termios.B9600, 38400: termios.B38400,
             57600: termios.B57600, 115200: termios.B115200}[args.baud]
    fd = os.open(args.port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    previous = None
    try:
        previous = termios.tcgetattr(fd)
        attrs = termios.tcgetattr(fd)
        attrs[0] &= ~(termios.IGNBRK | termios.BRKINT | termios.PARMRK | termios.ISTRIP |
                      termios.INLCR | termios.IGNCR | termios.ICRNL | termios.IXON |
                      termios.IXOFF | termios.IXANY)
        attrs[1] &= ~termios.OPOST
        attrs[2] &= ~(termios.CSIZE | termios.PARENB)
        attrs[2] |= termios.CS8 | termios.CREAD | termios.CLOCAL
        attrs[3] &= ~(termios.ECHO | termios.ECHONL | termios.ICANON | termios.ISIG | termios.IEXTEN)
        attrs[4] = attrs[5] = speed
        attrs[6][termios.VMIN] = attrs[6][termios.VTIME] = 0
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        termios.tcflush(fd, termios.TCIOFLUSH)
        os.write(fd, (args.command + "\r").encode())
        end = time.monotonic() + args.wait
        data = bytearray()
        while time.monotonic() < end:
            ready, _, _ = select.select([fd], [], [], min(0.2, max(0, end - time.monotonic())))
            if ready:
                try:
                    chunk = os.read(fd, 4096)
                except BlockingIOError:
                    continue
                if chunk:
                    data.extend(chunk)
                    end = min(end, time.monotonic() + 0.6)
        print(bytes(data).decode(errors="replace").replace("\r", ""), end="")
    finally:
        try:
            if previous is not None:
                termios.tcsetattr(fd, termios.TCSANOW, previous)
        finally:
            os.close(fd)


if __name__ == "__main__":
    main()
