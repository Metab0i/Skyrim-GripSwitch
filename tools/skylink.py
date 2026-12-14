"""Vendored SkyLink MCP client (stdio launcher). Same protocol as Temp/skylink.py."""
import json, subprocess, threading, queue, time

DLL = r"D:/Steam/steamapps/common/Skyrim Special Edition/Data/SKSE/Plugins/SkyLinkAI_Launcher/SkyLinkLauncher.dll"


class C:
    def __init__(self):
        self.p = subprocess.Popen(["dotnet", DLL], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, text=True, encoding="utf-8", bufsize=1)
        self.q = queue.Queue()
        self.id = 0
        threading.Thread(target=self._r, daemon=True).start()
        r = self.req("initialize", {"protocolVersion": "2024-11-05", "capabilities": {},
                                    "clientInfo": {"name": "thlc", "version": "1"}})
        self.send({"jsonrpc": "2.0", "method": "notifications/initialized"})
        assert "error" not in r, r

    def _r(self):
        for line in self.p.stdout:
            self.q.put(line)

    def send(self, o):
        self.p.stdin.write(json.dumps(o) + "\n")
        self.p.stdin.flush()

    def req(self, m, params, timeout=240):
        self.id += 1
        rid = self.id
        self.send({"jsonrpc": "2.0", "id": rid, "method": m, "params": params})
        end = time.time() + timeout
        while time.time() < end:
            try:
                line = self.q.get(timeout=max(1, end - time.time()))
            except queue.Empty:
                break
            try:
                msg = json.loads(line)
            except ValueError:
                continue
            if msg.get("id") == rid:
                return msg
        raise RuntimeError("no reply: " + m)

    def call(self, name, args=None, timeout=240):
        r = self.req("tools/call", {"name": name, "arguments": args or {}}, timeout)
        if "error" in r:
            raise RuntimeError(json.dumps(r)[:800])
        content = r.get("result", {}).get("content", [])
        text = next((c.get("text", "") for c in content if c.get("type") == "text"), "")
        return text if text else r.get("result")

    def json(self, name, args=None, timeout=240):
        """Call a tool and parse its JSON text result."""
        text = self.call(name, args, timeout)
        if isinstance(text, str):
            try:
                return json.loads(text)
            except ValueError:
                return {"raw": text}
        return text
