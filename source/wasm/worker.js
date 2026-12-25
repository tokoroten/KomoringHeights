/*
 * KomoringHeights, TSUME fork: WebAssembly build. GNU GPL version 3 (Copying.txt).
 * Source and build recipe: https://github.com/tokoroten/KomoringHeights (source/wasm).
 *
 * The message loop, appended to emscripten's loader (build.sh). As a classic Web Worker:
 *   out: { ready: true } once, when the module is up, or { failed: message } when it cannot be
 *   in : { id, question }  one tsume-batch question as an object (source/engine/user-engine/user-search.cpp)
 *   out: { id, answer }    the answer object, or { id, error } when the module trapped
 * The WebAssembly file has the script's own name with .wasm. In Node the loader is the module's export.
 */
if (typeof WorkerGlobalScope !== "undefined" && self instanceof WorkerGlobalScope) {
  const HASH_MB = 64;
  const engine = KhTsume({
    locateFile: () => self.location.href.replace(/\.js(\?.*)?$/, ".wasm"),
    print: () => {},
    printErr: () => {},
  });
  engine.then(() => self.postMessage({ ready: true }), (error) => self.postMessage({ failed: String(error) }));
  self.onmessage = (event) => {
    const { id, question } = event.data;
    engine.then((module) => {
      const answer = module.ccall("tsume_ask", "string", ["string", "number"], [JSON.stringify(question), HASH_MB]);
      self.postMessage({ id, answer: JSON.parse(answer) });
    }).catch((error) => self.postMessage({ id, error: String(error) }));
  };
}
