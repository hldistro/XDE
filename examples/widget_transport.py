"""Send newline-delimited widget messages over a nonblocking stream."""

from collections import deque
import json


class WidgetWriter:
    def __init__(self, sock, max_pending=1024 * 1024):
        self.sock = sock
        self.max_pending = max_pending
        self.pending = 0
        self.frames = deque()

    def send_json(self, message):
        frame = (json.dumps(message, separators=(",", ":")) + "\n").encode("utf-8")
        if self.pending + len(frame) > self.max_pending:
            raise BufferError("widget socket send queue is full")
        self.frames.append(memoryview(frame))
        self.pending += len(frame)
        self.flush()

    def flush(self):
        while self.frames:
            try:
                sent = self.sock.send(self.frames[0])
            except BlockingIOError:
                return
            if sent == 0:
                raise ConnectionError("widget socket closed during send")
            self.pending -= sent
            if sent == len(self.frames[0]):
                self.frames.popleft()
            else:
                self.frames[0] = self.frames[0][sent:]
