"""task 08 - one program, two hardware mappings.

Identical source on both machines; it reports which backend the *hardware* maps
to, so a laptop/box pair with equivalent capabilities must pick compatible
backends instead of failing on the chip difference."""
import json, os, platform

def backend():
    model = ""
    try:
        with open("/sys/firmware/devicetree/base/model", "rb") as f:
            model = f.read().split(b"\x00")[0].decode(errors="replace")
    except OSError:
        pass
    if os.path.exists("/dev/ttyAML0") or "Amlogic" in model or "meson" in model.lower():
        return "amlogic", model
    if os.path.exists("/dev/ttyS0") or platform.machine() in ("x86_64", "AMD64"):
        return "pc_x86", model or platform.machine()
    return "generic", model or platform.machine()

if __name__ == "__main__":
    b, detail = backend()
    print(json.dumps({"backend": b, "detail": detail, "machine": platform.machine()}, sort_keys=True))
