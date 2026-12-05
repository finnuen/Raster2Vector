// Reads the GGUF metadata header of a remote model with a range request and
// prints the keys we care about. Used to confirm architecture and chat template
// before downloading the whole file.
const url = process.argv[2];
const want = process.argv.slice(3);

const res = await fetch(url, { headers: { Range: "bytes=0-8388607" } });
const buf = Buffer.from(await res.arrayBuffer());
console.log("status", res.status, "bytes", buf.length);

let p = 0;
const u32 = () => { const v = buf.readUInt32LE(p); p += 4; return v; };
const u64 = () => { const v = buf.readBigUInt64LE(p); p += 8; return Number(v); };
const str = () => { const n = u64(); const s = buf.toString("utf8", p, p + n); p += n; return s; };

const magic = buf.toString("ascii", 0, 4); p = 4;
const version = u32();
const nTensors = u64();
const nKv = u64();
console.log({ magic, version, nTensors, nKv });

const types = {
  0: () => buf.readUInt8(p++),
  1: () => buf.readInt8(p++),
  2: () => { const v = buf.readUInt16LE(p); p += 2; return v; },
  3: () => { const v = buf.readInt16LE(p); p += 2; return v; },
  4: () => u32(),
  5: () => { const v = buf.readInt32LE(p); p += 4; return v; },
  6: () => { const v = buf.readFloatLE(p); p += 4; return v; },
  7: () => buf.readUInt8(p++) !== 0,
  8: str,
  9: () => { // array
    const t = u32(); const n = u64(); const out = [];
    const limit = Math.min(n, 4096);
    for (let i = 0; i < n; i++) {
      if (i < limit) out.push(types[t]());
      else { // skip remaining without storing
        const v = types[t]();
        void v;
      }
    }
    return n > limit ? [...out, `...(${n} total)`] : out;
  },
  10: () => u64(),
  11: () => { const v = buf.readBigInt64LE(p); p += 8; return Number(v); },
  12: () => { const v = buf.readDoubleLE(p); p += 8; return v; },
};

for (let i = 0; i < nKv; i++) {
  const key = str();
  const t = u32();
  if (!types[t]) { console.log("unknown type", t, "at", key); break; }
  let val;
  try { val = types[t](); } catch (e) { console.log("TRUNCATED at", key, t); break; }
  const s = typeof val === "string" ? val : JSON.stringify(val);
  if (want.length === 0 || want.some((w) => key.includes(w))) {
    console.log(`${key} = ${s.length > 1200 ? s.slice(0, 1200) + ` …[${s.length} chars]` : s}`);
  }
}
