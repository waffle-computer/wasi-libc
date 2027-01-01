// A small kernel for scripts/fork-call.c. Every thread and process is a Worker with an instance of
// its own. fork_call copies the caller's memory and enters the copy through wasi_thread_start.
// Usage: node fork-call-host.mts GUEST.wasm
import { readFileSync, writeSync } from "node:fs";
import { Worker, isMainThread, workerData } from "node:worker_threads";

const PAGE_BYTES = 65_536;
const MAX_PAGES = 512;
const MAX_PROCESSES = 64;
const MAIN_THREAD = 1;
const FIRST_PID = 1;
const RUNNING = -1;
const TRAPPED = 134;
const HANG_MS = 50_000;
const Errno = { SUCCESS: 0, BADF: 8, NOENT: 44 } as const;
const CHARACTER_DEVICE = 2;
const LAST_STREAM = 2;
const SignalMode = { CRITICAL_ENTER: 6, CRITICAL_EXIT: 7, CRITICAL_EXIT_DISPATCH: 8 } as const;
// Slots of the table that all Workers share. The status of a process is at STATUS + pid.
const Slot = { LAST_PID: 0, LAST_THREAD: 1, COPY_MS: 2, STATUS: 3 } as const;

type Entry = { thread: number; record: number } | null;
type Task = {
  module: WebAssembly.Module;
  memory: WebAssembly.Memory;
  table: Int32Array;
  pid: number;
  critical: number;
  entry: Entry;
};

class Ended extends Error {}

function rest(milliseconds: number): void {
  Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, milliseconds);
}

function run(task: Task): void {
  new Worker(new URL(import.meta.url), { workerData: task });
}

function end(task: Task, status: number): void {
  const slot = Slot.STATUS + task.pid;
  Atomics.compareExchange(task.table, slot, RUNNING, status);
  Atomics.notify(task.table, slot);
}

function wasi(task: Task) {
  const view = () => new DataView(task.memory.buffer);
  const noStrings = (count: number, bytes: number) => {
    view().setUint32(count, 0, true);
    view().setUint32(bytes, 0, true);
    return Errno.SUCCESS;
  };
  const clocks = [() => BigInt(Date.now()) * 1_000_000n, () => process.hrtime.bigint()];
  return {
    args_sizes_get: noStrings,
    environ_get: () => Errno.SUCCESS,
    environ_sizes_get: noStrings,
    clock_time_get(clock: number, _precision: bigint, out: number) {
      view().setBigUint64(out, clocks[clock]!(), true);
      return Errno.SUCCESS;
    },
    fd_close: () => Errno.BADF,
    fd_fdstat_get(fd: number, out: number) {
      if (fd > LAST_STREAM) return Errno.BADF;
      new Uint8Array(task.memory.buffer, out, 24).fill(0);
      view().setUint8(out, CHARACTER_DEVICE);
      return Errno.SUCCESS;
    },
    fd_prestat_get: () => Errno.BADF,
    fd_write(fd: number, vectors: number, count: number, out: number) {
      const chunks = Array.from({ length: count }, (_, index) => {
        const at = view().getUint32(vectors + index * 8, true);
        return Buffer.from(task.memory.buffer, at, view().getUint32(vectors + index * 8 + 4, true));
      });
      view().setUint32(out, writeSync(fd, Buffer.concat(chunks)), true);
      return Errno.SUCCESS;
    },
    path_open: () => Errno.NOENT,
    proc_exit(status: number) {
      end(task, status);
      throw new Ended();
    },
  };
}

function kernel(task: Task) {
  const { table } = task;
  let refusal = 0;
  return {
    runtime_proc: {
      fork_call(record: number) {
        if (task.critical !== 1) throw new Error("fork_call without deferred signals");
        if (refusal) return refusal;
        const from = new Uint8Array(task.memory.buffer);
        const initial = from.length / PAGE_BYTES;
        const memory = new WebAssembly.Memory({ initial, maximum: MAX_PAGES, shared: true });
        new Uint8Array(memory.buffer).set(from);
        rest(Atomics.load(table, Slot.COPY_MS));
        const pid = Atomics.add(table, Slot.LAST_PID, 1) + 1;
        if (pid >= MAX_PROCESSES) throw new Error("too many processes");
        run({ ...task, memory, pid, entry: { thread: MAIN_THREAD, record } });
        return pid;
      },
      signal(_signal: number, mode: number) {
        if (mode === SignalMode.CRITICAL_ENTER) task.critical++;
        if (mode === SignalMode.CRITICAL_EXIT || mode === SignalMode.CRITICAL_EXIT_DISPATCH) task.critical--;
        return 0;
      },
    },
    test: {
      critical: () => task.critical,
      refuse(rc: number) {
        refusal = rc;
      },
      copies_take(milliseconds: number) {
        Atomics.store(table, Slot.COPY_MS, milliseconds);
      },
      wait_child(pid: number) {
        Atomics.wait(table, Slot.STATUS + pid, RUNNING);
        return Atomics.load(table, Slot.STATUS + pid);
      },
    },
    wasi: {
      "thread-spawn"(record: number) {
        const thread = Atomics.add(table, Slot.LAST_THREAD, 1) + 1;
        run({ ...task, critical: 0, entry: { thread, record } });
        return thread;
      },
    },
  };
}

function importsFor(task: Task): WebAssembly.Imports {
  const known: Record<string, Record<string, WebAssembly.ImportValue>> = {
    ...kernel(task),
    env: { memory: task.memory },
    wasi_snapshot_preview1: wasi(task),
  };
  const imports: Record<string, Record<string, WebAssembly.ImportValue>> = {};
  for (const { module, name } of WebAssembly.Module.imports(task.module)) {
    imports[module] ??= {};
    imports[module][name] = known[module]?.[name] ?? (() => {
      throw new Error(`the guest called ${module}.${name}`);
    });
  }
  return imports;
}

function enter(task: Task): void {
  const { exports } = new WebAssembly.Instance(task.module, importsFor(task));
  if (task.entry) {
    (exports.wasi_thread_start as (thread: number, record: number) => void)(task.entry.thread, task.entry.record);
    return;
  }
  (exports._start as () => void)();
  end(task, 0);
}

function runTask(task: Task): void {
  try {
    enter(task);
  } catch (error) {
    if (error instanceof Ended) return;
    writeSync(2, `process ${task.pid}: ${(error as Error).stack}\n`);
    end(task, TRAPPED);
  }
}

async function main(): Promise<number> {
  const module = new WebAssembly.Module(readFileSync(process.argv[2]!));
  const memory = new WebAssembly.Memory({ initial: 64, maximum: MAX_PAGES, shared: true });
  const table = new Int32Array(new SharedArrayBuffer(4 * (Slot.STATUS + MAX_PROCESSES)));
  table.fill(RUNNING, Slot.STATUS);
  table[Slot.LAST_PID] = FIRST_PID;
  table[Slot.LAST_THREAD] = MAIN_THREAD;
  table[Slot.COPY_MS] = 0;
  run({ module, memory, table, pid: FIRST_PID, critical: 0, entry: null });
  const slot = Slot.STATUS + FIRST_PID;
  const outcome = Atomics.waitAsync(table, slot, RUNNING, HANG_MS);
  // A pending waitAsync doesn't keep Node alive.
  const alive = setInterval(() => {}, HANG_MS);
  if ((await outcome.value) === "timed-out") writeSync(2, "the guest hangs\n");
  clearInterval(alive);
  const status = Atomics.load(table, slot);
  return status === RUNNING ? TRAPPED : status;
}

if (isMainThread) process.exit(await main());
runTask(workerData as Task);
