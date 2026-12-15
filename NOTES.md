# Known Notes

## JIT Pool Wrap Cold-Reheat Cycle-Rounding Delta

When `ArmPpcJit::wrapPool()` resets the JIT code pool, hot blocks revert to the interpreter for `NOODS_JIT_HOT_VISITS` (16) visits before recompiling. Because a compiled JIT block accounts for its fixed `prefixCycles` across a block boundary whereas the interpreter steps instruction-by-instruction (and handles certain waitstate/branch rounding slightly differently), a pool wrap can introduce a small cycle-count drift relative to a non-wrapping run during the 16-visit cold-reheat window.

This delta is pre-existing (it reproduces identically with `NOODS_DIRECT_CHAIN=0` and `NOODS_JIT_DYN_CACHE=0`) and only appears when comparing a run that wrapped the pool against a run that did not wrap at the same frame. Runs with the same wrap schedule (such as small-pool stress `CHAIN=1` vs `CHAIN=0`) remain bit-exact against each other.
