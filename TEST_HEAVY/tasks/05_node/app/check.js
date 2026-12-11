const ref = require("/app/out/ref.json");
const r = require("/app/job.js")();
const ok = r.sha === ref.sha;
console.log((ok ? "MATCH " : "MISMATCH ") + JSON.stringify({ made_on: ref.arch, runs_on: process.arch,
  node: process.version, same_sha: ok, ms: r.ms }));
process.exit(ok ? 0 : 1);
