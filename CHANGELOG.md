# Changelog

## Unreleased

- **ICMP echo query NAT.** Echo requests now create mappings like UDP/TCP: through
  SNAT the inside source address and identifier are translated, and echo replies
  are restored without an ACL rule. Previously a LAN ping left the SNAT interface
  with its private source address. Related errors quoting an echo request (ICMP
  traceroute) are reverse-translated. Adds `netforge_icmp_mappings` and the
  `new_icmp_mapping`/`tracked_icmp` decision reasons. Worker mode owns echo state
  on owner zero.
- **Fleet journal version parsing.** A trailing comment on the `version` line
  (`version 5  # bump`) was rejected as a missing directive; it now follows the
  engine's comment rules and still rejects non-decimal or duplicate versions.
- **Fleet client response bound.** `GET /v1/config` returns a JSON-escaped
  configuration that can exceed 64 KiB for a valid configuration near the limit.
  The fleet client now uses the same 450000-byte bound as the health controller.
- **Agent UTF-8 contract.** A configuration with non-UTF-8 bytes (valid inside
  engine comments) was accepted at startup, but `GET /v1/config` then failed
  without an HTTP response. Agents now reject such configurations up front.
- **Differential flow-index test.** A deterministic generator drives the linear
  and indexed engines with UDP/TCP/ICMP traffic, replies, related errors, expiry
  and corrupted frames, requiring identical decisions and valid emitted checksums.

## 0.1.0 — 2026-11-06

Portable C++20 IPv4 dataplane with stateful UDP/TCP NAT and virtual services;
bounded workers, transactional reload, authenticated control/health/audit,
durable configuration recovery and journaled fleet reconciliation. Adds explicit
mTLS static nodes, restricted managed XDP, real DPDK ring/PCAP and AF_PACKET PMD
paths, bounded metrics, verified demos and source packaging.

Hosted Linux/macOS and capped fresh-container integration passed. The retained
network experiment checks48 trials and3,072 packets with no missing observations.
Hardware research is deferred; see [capabilities](docs/capabilities.md) and
[results](docs/results.md).

## Documentation and demo presentation refresh

Adds one-command demo launcher, browser packet walkthrough, current guides,
committed sanitized raw results and documentation checks. Moves development
chronology into the archive so it cannot be mistaken for current instructions.
The packet-engine behavior is unchanged by this presentation refresh.

[Historical implementation chronology](docs/archive/development/changelog.md).

## Demo prerequisite recovery

The demo now falls back to the existing C++20 compiler when CMake is missing.
Preflight validates tools/output/binary before creating a destination. Adds clear
recovery instructions for an earlier empty output directory and tests the direct
build on Linux/macOS. No global tools, npm settings or OS configuration are changed.

Automatic CI now uses Linux portable checks; macOS and live-backend acceptance
remain available through explicit Run workflow. Adds same-ref concurrency to
cancel obsolete runs. No historical failures or test capability are erased.

Compiler arguments in CXX are preserved for direct builds; CMake retains its own
compiler discovery. CI exercises both demo paths with CXX arguments.
