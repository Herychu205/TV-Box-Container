const crypto = require("crypto");
function run() {
  let s = 12345 >>> 0;
  const a = new Float64Array(300000);
  for (let i = 0; i < a.length; i++) { s = (Math.imul(s, 1103515245) + 12345) >>> 0; a[i] = s / 4294967296; }
  const t = Date.now();
  a.sort();
  const words = {};
  for (let i = 0; i < a.length; i++) { const k = "k" + Math.floor(a[i] * 997); words[k] = (words[k] || 0) + 1; }
  const json = JSON.stringify(Object.keys(words).sort().map((k) => [k, words[k]]));
  return { sha: crypto.createHash("sha256").update(Buffer.from(a.buffer)).update(json).digest("hex"),
           buckets: Object.keys(words).length, ms: Date.now() - t };
}
if (require.main === module) {
  const r = run();
  console.log(JSON.stringify({ arch: process.arch, node: process.version, sha: r.sha, buckets: r.buckets, ms: r.ms }));
}
module.exports = run;
