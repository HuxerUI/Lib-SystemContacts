import fs from "node:fs";
import path from "node:path";
import { pathToFileURL } from "node:url";

const modulePath = process.argv[2];
if (!modulePath) {
  console.error("Usage: node run_web_wasm_tests.mjs <path-to-emscripten-mjs>");
  process.exit(2);
}

const resolved = path.resolve(modulePath);
const wasmPath = resolved.replace(/\.mjs$/, ".wasm");
const wasmBinary = fs.readFileSync(wasmPath);

const nodeProcess = globalThis.process;

// HuxerUI Web binaries target ENVIRONMENT=web; present a minimal browser environment to the WASM test module.
globalThis.window = globalThis;
globalThis.self = globalThis;
if (typeof globalThis.location === "undefined") {
  globalThis.location = { href: "https://localhost/" };
}
if (typeof globalThis.document === "undefined") {
  globalThis.document = {
    currentScript: null,
    createElement: () => ({}),
  };
}

let exitStatus = 0;
let sawSuccess = false;

const { default: createHuxerUIApp } = await import(pathToFileURL(resolved).href);

// Temporarily hide Node's process global while the ENVIRONMENT=web shell initializes.
globalThis.process = undefined;
try {
  await createHuxerUIApp({
    wasmBinary,
    print: (line) => {
      console.log(line);
      if (String(line).includes("All Web contacts backend tests passed.")) {
        sawSuccess = true;
      }
    },
    printErr: (line) => {
      console.error(line);
    },
    onExit: (code) => {
      exitStatus = code;
    },
  });

  for (let i = 0; i < 300 && !sawSuccess && exitStatus === 0; ++i) {
    await new Promise((resolve) => setTimeout(resolve, 10));
  }
} finally {
  globalThis.process = nodeProcess;
}

if (exitStatus !== 0 || !sawSuccess) {
  console.error(`Web WASM test failed (exitStatus=${exitStatus}, sawSuccess=${sawSuccess})`);
  nodeProcess.exit(exitStatus || 1);
}
