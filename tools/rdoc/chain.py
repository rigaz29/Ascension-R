# The passes of a capture that draw into small colour targets (rdoc.ps1 chain <params>): "capture", "out",
# "max" (largest width, default 640). Each such draw's target and pixel-stage textures: size and format
# (with "save": [event ids], raw texels to <out>/<event>_<o|i><n>_<size>_<format>.bin). -> chain.log
import os, json, struct, time, traceback
P = json.load(open(os.environ["RDOC_PARAMS"], encoding="utf-8-sig"))
OUT = P["out"]
os.makedirs(OUT, exist_ok=True)
f = open(os.path.join(OUT, "chain.log"), "w", encoding="utf-8")


def log(s):
    f.write(s + "\n")
    f.flush()


try:
    import renderdoc as rd
    cap = rd.OpenCaptureFile()
    cap.OpenFile(P["capture"], "", None)
    res, ctl = cap.OpenCapture(rd.ReplayOptions(), None)
    log("opened %s" % res)
    texs = {str(t.resourceId): t for t in ctl.GetTextures()}
    acts = []

    def walk(al):
        for a in al:
            if a.flags & rd.ActionFlags.Drawcall:
                acts.append(a)
            walk(a.children)
    walk(ctl.GetRootActions())
    log("%d draws" % len(acts))
    mx = int(P.get("max", 640))
    for a in acts:
        o = [texs.get(str(r)) for r in a.outputs if r != rd.ResourceId.Null()]
        o = [t for t in o if t]
        if not o or o[0].width > mx or a.numIndices > 6:
            continue
        ctl.SetFrameEvent(a.eventId, False)
        st = ctl.GetPipelineState()
        ins = []
        try:
            for u in st.GetReadOnlyResources(rd.ShaderStage.Pixel):
                d = getattr(u, "descriptor", u)
                r = getattr(d, "resource", None) or d.resourceId
                t = texs.get(str(r))
                if t:
                    ins.append((t, d))
        except Exception as e:
            log("in: %r" % e)
        vp = st.GetViewport(0)
        s = "%d n=%d vp=%dx%d out" % (a.eventId, a.numIndices, vp.width, vp.height)
        for n, t in enumerate(o):
            s += " %dx%dx%d %s" % (t.width, t.height, t.msSamp, t.format.Name())
        s += " <-"
        for t, d in ins:
            s += " %dx%dx%d %s (%s)" % (t.width, t.height, t.msSamp, t.format.Name(), d.format.Name())
        log(s)
        if P.get("save") and a.eventId in P["save"]:
            for tag, lst in (("o", o), ("i", [t for t, _ in ins])):
                for n, t in enumerate(lst):
                    b = ctl.GetTextureData(t.resourceId, rd.Subresource(0, 0, 0))
                    open(os.path.join(OUT, "%d_%s%d_%dx%d_%s.bin" % (a.eventId, tag, n, t.width, t.height, t.format.Name())), "wb").write(bytes(b))
    log("done")
except Exception:
    log(traceback.format_exc())
finally:
    f.close()
    os._exit(0)
