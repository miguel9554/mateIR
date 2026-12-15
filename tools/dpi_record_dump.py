#!/usr/bin/env python3
"""Decode a +MATE_DPI_RECORD recording as text: the header, then one line per record.

Format: src/abi/dpi_recording_format.md.

  tools/dpi_record_dump.py FILE [--header-only] [--no-header] [--tables] [--summary]

Exit status: 0 = complete (END record seen), 3 = a valid prefix with no END record (run killed or
still running; a torn final record is reported and ignored), 1 = malformed file.
"""
import argparse
import struct
import sys

KINDS = {0: "INIT", 1: "EDGE", 2: "COMMIT", 3: "RESET", 4: "ASYNC", 5: "END"}
INPUT_KINDS = {0: "async", 1: "sync", 2: "clock", 3: "reset"}


class Malformed(Exception):
    pass


class Reader:
    def __init__(self, data, pos=0, end=None):
        self.d = data
        self.p = pos
        self.end = len(data) if end is None else end

    def left(self):
        return self.end - self.p

    def u8(self):
        if self.p >= self.end:
            raise Malformed("unexpected end of data")
        b = self.d[self.p]
        self.p += 1
        return b

    def varint(self):
        v = 0
        shift = 0
        while True:
            b = self.u8()
            v |= (b & 0x7F) << shift
            if not b & 0x80:
                return v
            shift += 7
            if shift > 70:
                raise Malformed("varint too long")

    def svarint(self):
        v = self.varint()
        return (v >> 1) ^ -(v & 1)

    def raw(self, n):
        if self.p + n > self.end:
            raise Malformed("unexpected end of data")
        b = self.d[self.p:self.p + n]
        self.p += n
        return b

    def string(self):
        return self.raw(self.varint()).decode("utf-8", "replace")

    def value(self, nbytes):
        return int.from_bytes(self.raw(nbytes), "little")


def parse_header(data):
    if data[:8] != b"MATEREC\0":
        raise Malformed("bad magic (not a MATE_DPI_RECORD file)")
    version, endian, _res, body_len = struct.unpack_from("<HBBQ", data, 8)
    if version != 1:
        raise Malformed("unsupported format version %d" % version)
    if endian != 1:
        raise Malformed("unsupported endianness %d" % endian)
    start = 20
    if start + body_len > len(data):
        raise Malformed("header is truncated")
    r = Reader(data, start, start + body_len)
    h = {"format_version": version, "endianness": "little"}
    h["mate_version"] = r.string()
    h["ir_hash"] = r.string()
    h["layout_hash"] = r.string()
    h["top"] = r.string()
    h["top_params"] = r.string()
    h["time_unit_exp"] = r.svarint()
    h["time_precision_exp"] = r.svarint()
    h["observables_enabled"] = r.u8()
    h["flops_initial_mode"] = r.u8()
    h["use_initial_values"] = r.u8()
    h["strict_flop_init"] = r.u8()
    inputs = []
    for _ in range(r.varint()):
        name = r.string()
        full = r.string()
        width = r.varint()
        signed = r.u8()
        kind = r.u8()
        clock = r.svarint()
        reset = r.svarint()
        off = r.varint()
        inputs.append(dict(name=name, full=full, width=width, signed=signed, kind=kind,
                           clock=clock, reset=reset, off=off))
    clocks = []
    for _ in range(r.varint()):
        name = r.string()
        src = r.varint()
        edge = r.u8()
        ins = [r.varint() for _ in range(r.varint())]
        qs = [r.varint() for _ in range(r.varint())]
        clocks.append(dict(name=name, src=src, edge=edge, inputs=ins, q=qs))
    resets = []
    for _ in range(r.varint()):
        name = r.string()
        src = r.varint()
        edge = r.u8()
        qs = [r.varint() for _ in range(r.varint())]
        resets.append(dict(name=name, src=src, edge=edge, q=qs))
    qslots = []
    for _ in range(r.varint()):
        width = r.varint()
        signed = r.u8()
        off = r.varint()
        clock = r.svarint()
        names = [(r.string(), r.string()) for _ in range(r.varint())]
        qslots.append(dict(width=width, signed=signed, off=off, clock=clock, names=names))
    params = []
    for _ in range(r.varint()):
        mod = r.string()
        leaf = r.string()
        width = r.varint()
        signed = r.u8()
        words = [r.value(8) for _ in range(r.varint())]
        params.append(dict(module=mod, name=leaf, width=width, signed=signed, words=words))
    if r.left() != 0:
        raise Malformed("%d unread header bytes" % r.left())
    h.update(inputs=inputs, clocks=clocks, resets=resets, qslots=qslots, params=params)
    return h, start + body_len


def qname(h, q):
    names = h["qslots"][q]["names"]
    return names[0][1] if names else "q%d" % q


def fmt(v, width):
    return "0x%x" % v if width > 1 else str(v)


def decode_records(data, pos, h):
    """Yields (kind, text, time, torn). A torn tail ends the iteration with kind 'TORN'."""
    last_t = 0
    n = len(data)
    while pos < n:
        try:
            r = Reader(data, pos)
            b = r.u8()
            kind = b & 7
            length = b >> 3
            if length == 31:
                length = r.varint()
            if r.p + length > n:
                yield "TORN", "torn record at byte %d (%d bytes of %d)" % (pos, n - r.p, length), last_t
                return
            p = Reader(data, r.p, r.p + length)
            pos = r.p + length
            if kind not in KINDS:
                raise Malformed("unknown record kind %d at byte %d" % (kind, pos))
            dt = p.svarint()
            t = (last_t + dt) & 0xFFFFFFFFFFFFFFFF
            last_t = t
            name = KINDS[kind]
            if kind == 0:
                seed = p.varint()
                mode = p.u8()
                use = p.u8()
                parts = []
                for i, inp in enumerate(h["inputs"]):
                    parts.append("%s=%s" % (inp["name"], fmt(p.value((inp["width"] + 7) // 8), inp["width"])))
                parts.append("|")
                for q, slot in enumerate(h["qslots"]):
                    parts.append("%s=%s" % (qname(h, q), fmt(p.value((slot["width"] + 7) // 8), slot["width"])))
                text = "INIT t=%d seed=%d mode=%d use_initial_values=%d %s" % (t, seed, mode, use, " ".join(parts))
            elif kind == 1:
                c = p.varint()
                parts = []
                while p.left():
                    i = p.varint()
                    inp = h["inputs"][i]
                    parts.append("%s=%s" % (inp["name"], fmt(p.value((inp["width"] + 7) // 8), inp["width"])))
                text = "EDGE t=%d clock=%d(%s) %s" % (t, c, h["clocks"][c]["name"], " ".join(parts))
            elif kind in (2, 3):
                d = p.varint()
                if kind == 3:
                    value = p.u8()
                    head = "RESET t=%d reset=%d(%s) value=%d" % (t, d, h["resets"][d]["name"], value)
                else:
                    head = "COMMIT t=%d clock=%d(%s)" % (t, d, h["clocks"][d]["name"])
                parts = []
                while p.left():
                    q = p.varint()
                    slot = h["qslots"][q]
                    parts.append("%s=%s" % (qname(h, q), fmt(p.value((slot["width"] + 7) // 8), slot["width"])))
                text = head + " " + " ".join(parts)
            elif kind == 4:
                v = p.varint()
                i = v >> 1
                inp = h["inputs"][i]
                if inp["width"] == 1:
                    val = v & 1
                else:
                    val = p.value((inp["width"] + 7) // 8)
                text = "ASYNC t=%d %s=%s" % (t, inp["name"], fmt(val, inp["width"]))
            else:
                text = "END t=%d" % t
            if p.left() != 0:
                raise Malformed("%s record has %d trailing bytes" % (name, p.left()))
            yield name, text.rstrip(), t
        except (Malformed, IndexError) as e:
            raise Malformed("%s (record starting at byte %d)" % (e, pos))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file")
    ap.add_argument("--header-only", action="store_true")
    ap.add_argument("--no-header", action="store_true")
    ap.add_argument("--tables", action="store_true", help="also print the signal tables")
    ap.add_argument("--summary", action="store_true", help="print only per-kind record counts")
    args = ap.parse_args()
    with open(args.file, "rb") as f:
        data = f.read()
    try:
        h, pos = parse_header(data)
    except (Malformed, struct.error) as e:
        print("error: %s" % e, file=sys.stderr)
        return 1
    out = sys.stdout
    if not args.no_header and not args.summary:
        out.write("HEADER format_version=%d endianness=%s mate_version=%s ir_hash=%s layout_hash=%s top=%s params=%r\n" % (
            h["format_version"], h["endianness"], h["mate_version"], h["ir_hash"], h["layout_hash"], h["top"],
            h["top_params"]))
        out.write("HEADER time_unit=1e%d time_precision=1e%d observables_enabled=%d flops_initial_mode=%d "
                  "use_initial_values=%d strict_flop_init=%d\n" % (
                      h["time_unit_exp"], h["time_precision_exp"], h["observables_enabled"],
                      h["flops_initial_mode"], h["use_initial_values"], h["strict_flop_init"]))
        out.write("HEADER inputs=%d clocks=%d resets=%d qslots=%d params=%d\n" % (
            len(h["inputs"]), len(h["clocks"]), len(h["resets"]), len(h["qslots"]), len(h["params"])))
        if args.tables:
            for i, inp in enumerate(h["inputs"]):
                out.write("INPUT %d %s width=%d kind=%s clock=%d reset=%d word=%d full=%s\n" % (
                    i, inp["name"], inp["width"], INPUT_KINDS[inp["kind"]], inp["clock"], inp["reset"], inp["off"],
                    inp["full"]))
            for i, c in enumerate(h["clocks"]):
                out.write("CLOCK %d %s source=%s edge=%s inputs=%s qslots=%s\n" % (
                    i, c["name"], h["inputs"][c["src"]]["name"], "pos" if c["edge"] == 1 else "neg",
                    ",".join(h["inputs"][x]["name"] for x in c["inputs"]), ",".join(map(str, c["q"]))))
            for i, r_ in enumerate(h["resets"]):
                out.write("RESETDOM %d %s source=%s active=%s qslots=%s\n" % (
                    i, r_["name"], h["inputs"][r_["src"]]["name"], "pos" if r_["edge"] == 1 else "neg",
                    ",".join(map(str, r_["q"]))))
            for i, q in enumerate(h["qslots"]):
                out.write("QSLOT %d width=%d clock=%d word=%d names=%s\n" % (
                    i, q["width"], q["clock"], q["off"], ";".join("%s|%s" % n for n in q["names"])))
            for p_ in h["params"]:
                out.write("PARAM %s.%s width=%d words=%s\n" % (
                    p_["module"], p_["name"], p_["width"], ",".join("0x%x" % w for w in p_["words"])))
    if args.header_only:
        return 0
    counts = {}
    complete = False
    status = 0
    try:
        for kind, text, _t in decode_records(data, pos, h):
            if kind == "TORN":
                out.write("TORN %s\n" % text)
                continue
            counts[kind] = counts.get(kind, 0) + 1
            if kind == "END":
                complete = True
            if not args.summary:
                out.write(text + "\n")
    except Malformed as e:
        print("error: %s" % e, file=sys.stderr)
        return 1
    if args.summary:
        out.write(" ".join("%s=%d" % (k, counts.get(k, 0)) for k in KINDS.values()) + "\n")
    if not complete:
        out.write("INCOMPLETE no END record (run killed or still running); records above are complete\n")
        return 3
    return status


if __name__ == "__main__":
    try:
        rc = main()
        sys.stdout.flush()
    except BrokenPipeError:
        # Reader closed the pipe (| head): not an error.
        sys.stderr.close()
        rc = 0
    sys.exit(rc)
