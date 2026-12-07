# Anteva Stage 0: advisory review (GPU cull parity and native stream poll latency)

* Date: 2026-12-06. Author: Claude (advisory only; Codex owns the hardware runs on the Windows
  RTX 3060 host). Sprint cutoff: 2026-12-08 05:33 HST.
* Basis: the setup as described by the owner. No Stage 0 Rust/wgpu/WGSL source was reachable
  from this session (it is not in `jjjiiioooqqq/omega-net`), so the findings below are risks
  and checks, not code-review findings against specific lines.
* Production engine: Rust / wgpu / WGSL. The Eden C++ workbench in `eden/` is a separate
  reference and is paused.

---

## Risk 1: wgpu (Vulkan) 1,000,000-cluster cull with exact ordered CPU parity

### 1.1 Results that can look right while proving less than "exact ordered parity"

1. **Order produced by atomics.** Any slot reservation with `atomicAdd`, whether per thread,
   per subgroup or per workgroup, makes the output order depend on scheduling. On NVIDIA it can
   look ordered on small or low-occupancy inputs and then diverge later. Deterministic order
   needs prefix-sum compaction: `out[exclusive_scan(flag)[i]] = i`.
2. **Sorting before comparing** proves set equality, not ordered parity. If downstream only
   needs the set, rename the check "set parity" rather than keeping the stronger name.
3. **Single-pass decoupled look-back scans** rely on forward progress between workgroups.
   WebGPU does not guarantee that. It usually works on NVIDIA Vulkan, but it is not a
   defensible basis for a parity gate. Use reduce → scan → scatter (three dispatches).
4. **Recomputing the predicate in two kernels.** If the flag is computed in the count pass
   and computed again in the scatter pass, the two compiled shaders may contract floating-point
   operations differently. A cluster on the boundary can then be counted but not written, or
   the reverse, which corrupts the list silently. Compute the flag once, store it (u32 or a
   bitmask; 1 M bits = 125 KB) and reuse it.
5. **Floating-point decision boundaries.** Rust `f32` does not fuse `a*b+c`. Vulkan lets the
   driver fuse a SPIR-V multiply and add into an FMA unless the instruction carries
   `NoContraction`, and WGSL gives no portable way to forbid it. Denormal flushing may differ,
   and WGSL lets implementations assume there are no NaNs or infinities. A cluster within a few
   ULP of a plane can therefore flip. With 1 M clusters × 6 planes, roughly one such near-tie
   per dataset is plausible, so a parity run can pass on one seed and fail on another for
   reasons unrelated to logic.
   * Dump the SPIR-V (naga CLI, then `spirv-dis`) and record whether `NoContraction` is
     present. If it is absent, assume fusion.
   * The CPU oracle must use the **same f32 bytes** that were uploaded, and the same plane
     coefficients (upload the CPU planes; do not rebuild them from a matrix on the GPU). It
     should evaluate in the shader's operation order in f32, and also compute each margin in f64.
   * Classify clusters whose |margin| falls inside a guard band, e.g.
     `8·ε_f32·(|n·c| + |d| + r)`, as boundary. Require exact ordered equality for the whole
     list. A mismatch outside the band is a bug; a mismatch inside it is reported, not hidden.
     For gate datasets, nudge boundary clusters out of the band (and log how many) so that exact
     parity is meaningful and deterministic.
   * Keep NaN and Inf out of the datasets: their GPU behaviour cannot be part of a parity
     contract.
6. **Stale results.** If the output and count buffers are not poisoned between runs, a skipped
   or failed dispatch leaves the previous correct answer in place. Causes include a captured
   validation error, a pipeline-creation failure that was only logged, a device loss, or a
   `map_async` error ignored after a timeout. That run then "passes".
   * Pass a per-run `run_id` uniform and have the shader echo it into the output header.
     Assert the echo before comparing.
   * Fill the list with a sentinel (`0xFFFF_FFFF`; `clear_buffer`'s zero is a valid index) and
     assert that `out[count..N]` still holds the sentinel.
   * Wrap pipeline creation and every submission in validation and out-of-memory error scopes,
     and fail on any error. Install an uncaptured-error handler that panics. Check the
     `map_async` result before reading.
7. **Silent overruns.** Depending on backend robustness settings, an out-of-bounds store may be
   discarded or clamped to the last element (naga's `Restrict` policy). Either way it is
   invisible. Size the output to N, assert `count ≤ N`, and use the sentinel tail check above.
8. **Same-code oracle.** A CPU port of the shader catches GPU and driver divergence, but not a
   logic error the two share (for example a plane sign or normalisation). Add about 20
   hand-checked geometric cases: straddling each plane, fully inside or outside, behind the
   camera, at the near plane, zero radius, huge radius. If an HZB or occlusion stage is part of
   the cull, the oracle must read back the GPU's HZB bytes and the shader must use
   `textureLoad`, not filtered sampling.
9. **Uniform and struct layout.** WGSL `vec3<f32>` has 16-byte alignment. Add a layout echo
   test (the shader copies the uniform struct to a debug buffer and the CPU compares bytes).

### 1.2 GPU timestamp boundaries that can mislead

1. **Timing the kernel but not the chain.** The gated interval must run from the first cull
   dispatch to the last write of the final list (flag, then scan, then scatter, then indirect
   arguments if they belong to the cull). With pass-level `timestamp_writes`, put the beginning
   index on the first pass and the end index on the last. Keep clears, uploads and the readback
   copy outside the interval, or report them separately.
2. **In-pass timestamps** (`TIMESTAMP_QUERY_INSIDE_PASSES`) are native-only. A Vulkan
   timestamp latches when earlier commands reach one pipeline stage, and later dispatches are not
   held back by it. Per-dispatch intervals can therefore overlap, or read near zero. Use them only
   for rough attribution, never as the gate number.
3. **Overlap with earlier GPU work.** Without isolation, the interval can include the tail of
   earlier independent work or miss the start of this work, depending on the stage the backend
   latches at. Report two numbers: isolated latency (one submission per iteration, wait for idle
   between iterations) and batched throughput (K iterations in one submission, total ÷ K).
4. **Clock state.** An RTX 3060 drops to idle clocks quickly, so isolated iterations separated
   by CPU waits can run slow. Warm up for at least 1–2 s, and say how many warm-up iterations
   were discarded. Log `nvidia-smi --query-gpu=clocks.gr,clocks.mem,pstate,temperature.gpu,power.draw --format=csv -lms 100`
   during the run.
5. **Units and validity.** Convert ticks with `queue.get_timestamp_period()`; do not assume
   1 ns. Assert `end > begin` and nonzero values. Use a ring of query sets, so that an index is
   never reused before its resolve has been read.
6. **CPU wall time is not GPU time.** The time from submit to `poll(Wait)` includes submission,
   driver and WDDM queueing, and fence latency. Report it as its own line.
7. **WDDM preemption.** GPU timestamps measure GPU-timeline wall time, which includes
   preemption by DWM and other GPU clients when the 3060 drives the display. Record whether
   hardware-accelerated GPU scheduling is on, whether a display is attached and which
   background apps are running.
8. **Memory placement.** A buffer created with `MAP_WRITE` may live in host-visible memory and
   be read over PCIe. Timed inputs should be device-local `STORAGE | COPY_DST` buffers filled
   through staging or `write_buffer`.
9. **Selectivity.** Compaction cost (and atomic contention in any atomic variant) depends on
   the visible fraction. Report about 1 %, 50 % and 99 % visible cameras.
10. **Build flags.** Debug builds enable validation through `InstanceFlags::from_build_config()`.
    Time release builds without `VALIDATION`/`DEBUG` instance flags, and run the correctness
    pass separately with validation on.

### 1.3 Smallest defensible design

* Pass A (workgroup size 256): `flag[i] = visible(i)` for `i < N`, else 0. Every invocation
  reaches the barriers; the tail block does not return early. Store the flags, then write a
  workgroup reduction to `block_sum[wg]`.
* Pass B (a single workgroup, 256 invocations × 16 entries ≥ 3,907 blocks): exclusive scan of
  `block_sum` into `block_offset`, and write the total to `header.count`.
* Pass C: a local exclusive scan of the **stored** flags, then
  `out[block_offset[wg] + local] = i`.
* All three dispatches can sit in one compute pass; wgpu inserts the storage barriers between
  dispatches. No atomics touch the output path, and no workgroup spins on another.

### 1.4 Evidence to report

* Ordered equality of `count` and the full list, byte for byte, **and** per-cluster flag
  equality, with the first mismatch shown (index, CPU and GPU flags, f64 margin, boundary or
  not). Matching flags with differing lists means a compaction bug; differing flags means the
  predicate or floating point.
* The boundary-cluster count per dataset and the rule used to generate the datasets.
* Determinism: at least 100 repeats per dataset, with an identical output hash (count plus
  list) every time, equal to the CPU hash.
* Datasets: at least 3 seeds or cameras × 3 selectivities, plus the hand-checked edge set.
* Anti-staleness: `run_id` echo, sentinel tail, empty error scopes.
  Optional: `PIPELINE_STATISTICS_QUERY` invocation count equals `ceil(N/256)·256`.
* Timing: the full-chain GPU interval, with median, p95 and max over at least 200 warm
  iterations, both isolated and batched; the clock log; the timestamp period; driver, wgpu and
  Vulkan versions; adapter info confirming the Vulkan backend; HAGS and display state; whether
  `NoContraction` is present.

---

## Risk 2: 4-GiB native stream (bounded completion, per-record CRC, ≥125 MiB/s packed, ≥300 MiB/s decoded, poll p99 ≤ 0.75 ms, worst wall ≤ 2 ms)

### 2.1 Likely cause of worst-poll misses

The consumer receives owned decoded buffers and frees them inside the timed poll, so allocator
work is part of the measurement. On Windows, Rust's default allocator is the process heap.
Large blocks (roughly ≥ 0.5–1 MiB) bypass it and go straight to
`VirtualAlloc`/`VirtualFree`. Releasing a touched block unmaps its pages, which needs TLB
invalidation across the CPUs running the process. That cost grows with buffer size and with
the number of records drained in one poll, which matches a heavy tail. The allocation side
then takes demand-zero page faults on fresh pages in the decoder. Node's garbage collection and
`ArrayBuffer` release were the analogous failure. Confirm this with the allocation counters
and the on-CPU split in 2.4 rather than assuming it.

### 2.2 Smallest defensible fix: recycle, do not free

A fixed pool of N decode buffers, each with capacity equal to the maximum decoded record size
(taken from the stream index), allocated and **pre-touched** before the stream starts. Hand
them to the consumer as an RAII handle whose `Drop` pushes the buffer back to a bounded,
lock-free free list. Consumer code changes very little: it still drops the record, but the drop
is now O(1) and never reaches the allocator. The decoder takes from the free list, and an empty
pool makes the decoder wait (only the decoder). That backpressure is also the in-flight memory
bound (N × capacity), which gives bounded completion.

```rust
// Sketch (crossbeam-queue). Exactly n buffers exist, so push-back can never fail.
pub struct Pool { free: crossbeam_queue::ArrayQueue<Vec<u8>>, pub cap: usize }
pub struct PooledBuf { pub buf: Vec<u8>, pool: std::sync::Arc<Pool> }

impl Pool {
    pub fn new(n: usize, cap: usize) -> std::sync::Arc<Pool> {
        let free = crossbeam_queue::ArrayQueue::new(n);
        for _ in 0..n {
            let mut v = Vec::with_capacity(cap);
            v.resize(cap, 0xA5); // write every page now: committed and resident before the run
            v.clear();           // length 0, capacity kept
            free.push(v).unwrap();
        }
        std::sync::Arc::new(Pool { free, cap })
    }
    /// Decoder side only. `None` means the pool is exhausted: the worker waits (backpressure).
    pub fn try_take(self: &std::sync::Arc<Self>) -> Option<PooledBuf> {
        self.free.pop().map(|buf| PooledBuf { buf, pool: self.clone() })
    }
}
impl Drop for PooledBuf {
    fn drop(&mut self) {
        let mut v = std::mem::take(&mut self.buf); // leaves an empty Vec: no allocation
        v.clear();
        let _ = self.pool.free.push(v);            // O(1), lock-free, cannot be full
    }
}
```

Compile-checked on 2026-12-07 (Rust stable, crossbeam-queue 0.3) under a counting global
allocator: 1,000 take/fill/drop cycles made 0 allocations and 0 frees, an exhausted pool
returned `None`, and all buffers came back. That run was on Linux; Windows timing is Codex's to
measure.

The decoder must never grow a buffer beyond `cap`. Reject or flag records above `cap` (and
count them) instead of reallocating.

**Not defensible:** moving `drop` just past `t1` on the same thread. That hides the cost in the
frame, and the production main thread still pays it. Removing outliers from the worst-case
figure is not defensible either.

**Guard conditions to confirm in review.** These are one-liners if any is violated.

* The poll never blocks or waits; it uses `try_*` only. A Windows timed wait
  (`recv_timeout`, `park_timeout`, condvar timeouts) rounds up to the timer tick, which is
  1 ms with `timeBeginPeriod(1)` and up to 15.6 ms without.
* No `Mutex` is shared with workers on the poll path. `SRWLock` has no priority inheritance, so
  a worker preempted while holding it stalls the poll for a whole quantum. Use a bounded
  lock-free completion queue.
* CRC and decode run only on workers. The poll never touches payload bytes.
* The consumer thread does no logging or console output during the run. Sample arrays are
  preallocated.
* Each poll drains a bounded number of items, so a backlog cannot make one poll long.
* Second, conditional change. Apply it only if attribution shows the consumer being preempted
  by its own workers: size the worker count to what the codec needs (300 MiB/s is 1–2 cores for
  LZ4- or zstd-class decoders) and run workers at `THREAD_PRIORITY_BELOW_NORMAL`. Report this as
  a separate configuration.

### 2.3 Distinguishing scheduling outliers from poll work

Keep one record per poll in a preallocated array, read outside `[t0, t1]`:

| Field | Source | Meaning |
|---|---|---|
| `wall` | `Instant` (QPC) | gated metric |
| `oncpu` | `QueryThreadCycleTime` delta, converted with a TSC rate calibrated at startup (200 ms busy spin vs QPC) | time this thread actually ran, including kernel work charged to it, such as page-fault handling |
| `offcpu` | `wall − oncpu` | descheduled **or** interrupted; ISR/DPC cycles are not charged to the thread |
| `cpu0`, `cpu1` | `GetCurrentProcessorNumberEx` at t0 and t1 | a change means the thread was switched out |
| `items` | consumer | records drained |
| `allocs`, `frees` | counting global allocator with thread-local counters (diagnostic run) | must be 0 inside the poll |
| `pf` | `GetProcessMemoryInfo` page-fault delta | fault storms (process-wide, coarse) |

Classify every poll over 0.75 ms:

* **Scheduling or system**: `offcpu ≥ 50 %` of `wall`, or `cpu0 ≠ cpu1`.
* **Poll work**: `oncpu` dominates. Look at `allocs`, `frees`, `pf` and `items`.

Controls:

* **(a) Null poll.** The same thread, at the same cadence, records only timestamps while the
  stream runs. Its tail is the noise floor under this load.
* **(b) Idle-stream run.** The same harness with no stream running gives the baseline OS
  jitter.

If the real poll's tail matches the null poll's, the stream code is not the cause.

For attribution, capture one ETW trace of a full run, for example
`wpr -start CPU -start VirtualAllocation -filemode` … `wpr -stop stage0.etl` (check names with
`wpr -profiles`). Add TraceLogging markers at poll start and end, or log the QPC times of the
outliers; ETW timestamps are QPC-based. WPA then shows, for each outlier, who ran instead: one
of our own workers, another process, or a driver DPC or ISR.

Acceptance stays on raw wall time. The classification guides fixes; it does not remove samples.
If an external event such as a Defender scan or Windows Update produces the worst poll, rerun
under documented conditions and report every run.

### 2.4 Evidence to report

* **Configuration**: CPU and core counts, RAM, storage model, filesystem, Windows build, power
  plan, HAGS, Defender exclusions, Rust toolchain, allocator, build profile, thread counts and
  priorities, pool N × capacity, record count and size distribution, codec, CRC variant, and
  cache state with the method used.
* **Correctness**: records delivered equal records expected, with contiguous sequence numbers;
  CRCs verified equal record count, with 0 failures. Negative control: a copy with one flipped
  bit is detected at the right record, the error surfaces, every thread joins within a stated
  bound (no hang), and the pool fully returns.
* **Throughput** over the span from open to final completion: packed ≥ 125 MiB/s and decoded
  ≥ 300 MiB/s (MiB = 2^20). Report cold and warm cache separately; after the first run a 4 GiB
  file sits in the standby cache. For cold runs use `FILE_FLAG_NO_BUFFERING` with aligned I/O,
  or purge the standby list.
* **Poll**: number of polls; p50, p90, p99, p99.9 and max wall time; histogram; 0 allocations
  and 0 frees inside the poll window (diagnostic run); the 2.3 classification for every poll
  over 0.75 ms; the null-poll distribution.
* **Repeats**: at least 5 full 4-GiB runs. Each run must meet both p99 and worst; report the
  maximum of the per-run worst values. One passing run does not bound a worst case. For
  example, the Eden verifier, which picks fresh random coordinates each run, found a
  2-in-25,322 coverage gap on its latest run that earlier runs had missed.
* **Bounded completion**: peak in-flight buffers ≤ N and bytes ≤ N × capacity; per-record
  latency at p99 and max; completion time after the last read; no buffers leaked at exit.
* **Cadence**: polls at a realistic frame rate (60 or 120 Hz with simulated frame work) plus a
  tight-loop stress run. State exactly where t0 and t1 sit (t0 before the first `try_pop`, t1
  after the last).
