# WebAssembly build (TSUME fork)

KomoringHeights as a Web Worker that answers `tsume-batch` questions (`source/engine/user-engine/user-search.cpp`), one
JSON object in, one out. [Tsume.Quest](https://tsume.quest) runs it as a separate program beside its puzzle workshop, to
look for a second mate longer than the workshop's own checker reads.

Licence: GNU GPL version 3, like the rest of this repository (`Copying.txt`). The two output files are a build of this
source; whoever passes them on has to say where this source is.

## Build

From the root of the repository, with Docker (no network is used inside the container):

```sh
docker run --rm --network none -v "$PWD":/src emscripten/emsdk:7.0.5 bash /src/source/wasm/build.sh
```

Output, in `build-wasm/`: `kh-tsume-<digest>.js` (emscripten's loader and `worker.js`) and `kh-tsume-<digest>.wasm`. The
digest is the first 16 hex digits of the sha256 of the two files put together. The same commit and the same image give
the same bytes. The output also contains parts of emscripten's runtime (MIT), musl (MIT) and LLVM's libc++, libc++abi and
compiler-rt (Apache License 2.0 with LLVM Exceptions).

It needs WebAssembly SIMD (128 bits). It takes about 160 MB of memory, 64 MB of them the stack, and one thread.

## Use

```js
const worker = new Worker("kh-tsume-<digest>.js");   // finds the .wasm by its own name
worker.onmessage = ({ data }) => console.log(data);  // { ready: true }, then { id, answer } or { id, error }
worker.postMessage({ id: 1, question: { sfen: "...", nodes: 1000000, multipv: "all", keepTable: true } });
```

Every question starts from an empty table (hash 64 MB, `worker.js`), so an answer depends on the question alone. `keepTable` only lets
the checks of one `multipv` question share the table. Answers and node counts are those of the native build with
the same `hash=`. Write both hands in the SFEN: a hand left out is an empty hand.

## What differs from the native build

* `TSUME_SINGLE_THREAD` (`thread.h`, `thread.cpp`, `usi.cpp`): no threads; the search runs in `start_searching()` on the
  caller, and `isready` has no keep-alive thread.
* `extra/bitop.h`: `LSB32` / `LSB64` for `__EMSCRIPTEN__`, as for the other GCC-like targets.
* `wasm/tsume_wasm.cpp` in place of `main.cpp`; there is no USI loop.
* SSE4.2 code through emscripten's SIMD headers; the two popcount intrinsics are compiler builtins.
