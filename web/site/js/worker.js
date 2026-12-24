// Runs the compiler away from the page, so that typing stays smooth and an
// endless loop can be stopped by ending this worker.

import createLoonie from "../wasm/loonie.js";

const kMaxHeapMegabytes = 256;
const kFileName = "playground.loonie"; // for error messages

const loonie = createLoonie({
  onOutput: (bytes) => postMessage({ type: "output", bytes }),
});

onmessage = async ({ data: { type, id, source } }) => {
  const module = await loonie;
  const start = performance.now();
  const json =
    type === "run"
      ? module.ccall("loonie_run", "string", ["string", "string", "number"], [kFileName, source, kMaxHeapMegabytes])
      : module.ccall("loonie_explain", "string", ["string", "string"], [kFileName, source]);
  const milliseconds = performance.now() - start;
  postMessage({ type: "done", id, result: JSON.parse(json), milliseconds });
};
