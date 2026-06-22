# libtools API Notes

## Error Model

All public functions return `0` on success or a negative `errno` value on failure. Functions that create objects return the object through an output parameter.

## Ownership

Objects returned by the library must be freed with the matching `lt_*_free` function. Callback `user_data` is never owned or freed by the library.

## Event Loop

`lt_loop_t` is single-threaded. File descriptor watchers do not close user-owned file descriptors. Timer and signal watchers close the file descriptors created internally by libtools.

## ABI

Resource structs are opaque in public headers. Shared-library exports use `LT_API`; internal symbols are hidden by default.

## Serial And Binary Helpers

`lt_serial_t` wraps Linux serial devices with C99/POSIX-style APIs: open/configure/free, standard baud rates, 5-8 data bits, parity, stop bits, software/hardware flow control, nonblocking mode, exclusive locking, flush/drain/break, modem control lines, device listing, and Linux RS485 ioctls when available. Unsupported driver or platform features return `-ENOTSUP`.

`lt_tty_t` style state is represented by `lt_tty_state_t` and supports entering raw terminal mode and restoring it. `lt_hex`, `lt_base64`, `lt_crc`, and `lt_time` provide binary display/parsing, JSON-safe transport encoding, Modbus CRC16, and monotonic/wall-clock timestamps.

`lt_gsm7` provides GSM 03.38 default alphabet helpers: UTF-8 text to septets, septets to UTF-8 text, packed septet encode/decode, extension table support, and UDH bit-offset packing. `lt_utf` provides strict or replacement-mode UTF-8 to UTF-16BE/UCS2 conversion, UTF-16BE to UTF-8 conversion, codepoint append, and UTF-16 unit counting. `lt_sms` builds on both to decode and encode SMS PDU data for SMS-DELIVER and SMS-SUBMIT, including SMSC/address semi-octets, PID/DCS, SCTS timestamps, GSM7/UCS2/8-bit user data, concatenation UDH, JSON summaries, and segment estimation.

## File And Hash Helpers

`lt_file` provides root-scoped file helpers for embedded Web daemons: safe relative path joining, stat/list/open under a shared root, `mkdir -p`, parent directory creation, atomic write, and remove. Paths are normalized as relative paths; absolute paths, `..`, URL-like paths, final symlinks, and intermediate symlink traversal are rejected by root-scoped helpers.

`lt_hash` provides zero-dependency SHA-256 with streaming, one-shot hex, and file hashing APIs. `LT_SHA256_HEX_LEN` includes the trailing NUL byte.

`lt_http` includes helpers used by resumable uploads and downloads: unsigned integer header parsing, no-body responses, and HTTP Range parsing. `lt_tcp` includes nonblocking listen/accept/connect helpers and peer address formatting.

`lt_domain` normalizes DNS-style domain names, folds ASCII case, trims a trailing dot, validates label length, and provides suffix/subdomain matching. `lt_filter` is a small DNS filtering rule engine supporting hosts entries, bare domains, `.example.com`, `*.example.com`, AdGuard/ABP DNS-style `||domain^`, and allow rules `@@||domain^`; unsupported browser-resource rules are counted rather than treated as fatal. `lt_cache` is a bounded TTL/LRU byte cache used by DNS and Web tools.

`lt_ring` is a bounded byte history buffer. It keeps the newest bytes, tracks total bytes written, can snapshot into `lt_buf_t`, and supports binary-safe substring search for expect-style windows.

`lt_telnet` is a minimal Telnet NVT helper. It strips Telnet IAC negotiation from payload, handles escaped `IAC`, skips subnegotiation, replies to `DO/DONT/WILL/WONT`, accepts ECHO/SGA by default, and can escape outbound data for Telnet peers.

`lt_random` provides small Linux-friendly helpers for daemon tokens and IDs: `lt_random_bytes` fills caller-owned memory, and `lt_random_hex` encodes random bytes as lowercase hex. `/dev/urandom` is preferred, with a process-local fallback for constrained environments.

`lt_prng` is a deterministic xorshift64* helper for repeatable simulations and tests. `lt_rate` is a small token bucket for per-client limits. `lt_tick` helps fixed-rate loops poll due simulation steps with a catch-up cap.

## serialtool

`serialtool` is a formal daemon/tool built on libtools:

```sh
serialtool list
serialtool connect /dev/ttyUSB0 --baud 115200 --timestamp --hex --log ./uart.jsonl
serialtool serve --bind 127.0.0.1 --port 8082
serialtool replay ./uart.jsonl --to /dev/ttyUSB0 --baud 115200
```

The Web mode serves a static browser UI and REST/WebSocket APIs for sessions, profiles, ports, capture control, text/HEX/base64 send, modem control, and live RX/TX events. It defaults to loopback binding; non-loopback binding requires an admin token generated at startup or configured in `[server] admin_token`.

## filexfer

`filexfer` is a formal daemon/tool built on libtools:

```sh
filexfer serve --root /data/share --bind 127.0.0.1 --port 8090 --tcp-port 8091 --token auto
filexfer list http://host:8090/ --token TOKEN --path firmware/
filexfer push ./image.bin http://host:8090/inbox/ --token TOKEN
filexfer push ./image.bin http://host:8090/inbox/ --token TOKEN --resume
filexfer pull http://host:8090/files/inbox/image.bin --output ./image.bin --token TOKEN --resume
filexfer cancel UPLOAD_ID --server http://host:8090 --token TOKEN
```

REST API:

- `GET /` and `GET /assets/*`: static browser UI.
- `GET /api/health`: service name, version, upload count, TCP port, and capability list.
- `GET /api/files?path=`: root-scoped directory listing.
- `GET /download/{relative_path}`: token-protected download with `Range` / `206` support.
- `POST /api/uploads`: create or reuse an active upload by path, size, and SHA-256.
- `HEAD /api/uploads/{id}`: return `Upload-Offset` and `Upload-Length`.
- `PATCH /api/uploads/{id}`: append bytes at `Upload-Offset`.
- `POST /api/uploads/{id}/commit`: verify SHA-256 and atomically publish.
- `DELETE /api/uploads/{id}`: cancel an active upload.
- `GET /api/transfers`: recent transfer state.

TCP protocol `filexfer/1` is line-oriented for control and raw for payload:

```text
HELLO token filexfer/1
PUT path size sha256
GET path offset
READY upload_id offset chunk_size
DATA size sha256
DONE sha256
ERROR message
```

HTTP is the browser and compatibility path; TCP is the CLI fast path. All file paths are constrained to `--root`; uploads are staged under `.filexfer/tmp`, committed with SHA-256 verification and atomic rename, and upload lifecycle events are appended to `.filexfer/state.jsonl`.

## cligw

`cligw` is a Telnet CLI gateway and automation bridge built on libtools:

```sh
cligw serve --config ./cligw.conf --bind 127.0.0.1 --http-port 8084 --telnet-port 2323 --token off
cligw serve --profile router=192.168.1.1:23 --prompt "# "
cligw sessions --server http://host:8084 --token TOKEN
cligw expect --server http://host:8084 --session dut1 --send "show version" --expect "# " --timeout 3000
```

REST API:

- `GET /` and `GET /assets/*`: static browser UI.
- `GET /api/health`: service name, version, profile/session counts, token mode, and capabilities.
- `GET /api/profiles`: configured upstream Telnet profiles.
- `GET /api/sessions`: persistent named session list.
- `POST /api/sessions`: create or attach a named session with JSON fields `profile` and `name`.
- `GET /api/sessions/{id}`: session snapshot with recent output as base64.
- `POST /api/sessions/{id}/send`: send `text`, `send`, or `data_b64` to upstream.
- `POST /api/sessions/{id}/expect`: optionally send data, then wait for `expect` or `regex` within the session ring buffer.
- `POST /api/sessions/{id}/close`: close the upstream Telnet connection but keep the persistent session record.

WebSocket endpoint:

- `GET /ws/sessions/{id}?token=...`
- Client events: `attach`, `send_text`, `send_b64`, `resize`, `ping`.
- Server events: `snapshot`, `output`, `status`, `pong`, `error`.

Telnet gateway:

```text
token TOKEN
open PROFILE SESSION
attach SESSION
list
quit
```

After `open` or `attach`, ordinary bytes are forwarded to the upstream Telnet CLI. Client disconnect only detaches the observer; it does not destroy the named session. v1 intentionally supports only upstream Telnet services, not local shell, local PTY, SSH, TLS, or stored upstream credentials.

## dotsroomd

`dotsroomd` is a Web two-player Dots and Boxes room daemon built on libtools:

```sh
dotsroomd serve --bind 127.0.0.1 --port 8085
dotsroomd serve --bind 0.0.0.0 --port 8085 --room-ttl 3600
```

REST API:

- `GET /` and `GET /assets/*`: static Canvas/WebSocket browser UI.
- `GET /api/health`: service name, version, room count, and capabilities.
- `POST /api/rooms`: create a room with JSON fields `name`, optional `boxes_w`, optional `boxes_h`; returns `room_id`, `join_token`, creator `session_token`, `player_id=p1`, and snapshot.
- `POST /api/rooms/{id}/join`: join using `join_token`; first joiner becomes `p2`, later joiners become spectators.
- `GET /api/rooms/{id}?token=`: fetch snapshot with join token or session token.

WebSocket endpoint:

- `GET /ws/rooms/{id}?token=SESSION_TOKEN`
- Client events: `hello`, `claim_edge`, `ping`.
- Server events: `room_snapshot`, `move_applied`, `player_changed`, `game_finished`, `pong`, `error`.

Game rules are server-authoritative. A move claims one horizontal or vertical edge, using `dir`, `row`, `col`, and optional `version`. Completing one or two boxes scores for the current player and grants another move; otherwise the turn changes. The game ends when all boxes are claimed, with winner `p1`, `p2`, or `none` for draw.

## trailroomd

`trailroomd` is a Web multiplayer trail arena daemon built on libtools:

```sh
trailroomd serve --bind 127.0.0.1 --port 8086
trailroomd serve --bind 0.0.0.0 --port 8086 --room-ttl 3600
```

REST API:

- `GET /` and `GET /assets/*`: static Canvas/WebSocket browser UI.
- `GET /api/health`: service name, version, room count, and capabilities.
- `POST /api/rooms`: create a room and return `room_id`, `join_token`, creator `session_token`, `player_id=p1`, and snapshot.
- `POST /api/rooms/{id}/join`: join with `join_token`; seats are filled up to 8 players, later clients become spectators.
- `GET /api/rooms/{id}?token=`: fetch snapshot with join token or session token.

WebSocket endpoint:

- `GET /ws/rooms/{id}?token=SESSION_TOKEN`
- Client events: `hello`, `ready`, `input`, `set_name`, `ping`.
- Server events: `room_snapshot`, `game_snapshot`, `round_started`, `round_ended`, `player_changed`, `game_finished`, `pong`, `error`.

Game rules are server-authoritative. Clients send only input direction (`turn=-1|0|1`). The server runs a 30Hz simulation, broadcasts snapshots at 10Hz, tracks trails in a collision grid, awards one point to the last survivor in each round, and ends the game when a player reaches 5 points.

## dashroomd

`dashroomd` is a Web multiplayer action arena daemon built on libtools:

```sh
dashroomd serve --bind 127.0.0.1 --port 8087
dashroomd serve --bind 0.0.0.0 --port 8087 --room-ttl 3600
```

REST API:

- `GET /` and `GET /assets/*`: static Canvas/WebSocket browser UI.
- `GET /api/health`: service name, version, room count, and capabilities.
- `POST /api/rooms`: create a room and return `room_id`, `join_token`, creator `session_token`, `player_id=p1`, and snapshot.
- `POST /api/rooms/{id}/join`: join with `join_token`; seats are filled up to 8 players, later clients become spectators.
- `GET /api/rooms/{id}?token=`: fetch snapshot with join token or session token.

WebSocket endpoint:

- `GET /ws/rooms/{id}?token=SESSION_TOKEN`
- Client events: `hello`, `ready`, `input`, `set_name`, `ping`.
- Server events: `room_snapshot`, `game_snapshot`, `round_started`, `round_ended`, `player_changed`, `game_finished`, `pong`, `error`.

Game rules are server-authoritative. Clients send movement vector, aim in milliradians, fire, and dash intent; they never submit position, health, hits, or score. The server runs a 30Hz simulation, broadcasts snapshots at 10Hz, handles projectile hits, dash invulnerability/knockback, pickups, kill scoring, round wins, and ends the game when a player reaches 7 points.

## Network And Packet Helpers

`lt_net` provides Linux-first local network collection helpers. It reads `/proc/net/dev`, `/proc/net/snmp`, `/proc/net/netstat`, `/proc/net/sockstat`, `/proc/net/softnet_stat`, conntrack count/max files, `/proc/net/nf_conntrack` when available, and low-cost interface metadata from sysfs, `getifaddrs`, `/proc/net/route`, and `/proc/net/arp`. Missing kernel files or permissions are represented as unavailable or empty fields rather than hard failures where possible.

`lt_sample` stores fixed-size time series, computes counter deltas and rates, and treats counter reset/wrap as a zero delta. `lt_packet` classifies Ethernet/IPv4/IPv6/ARP/TCP/UDP/ICMP headers, VLAN/QinQ tags, TCP flags, ICMP type/code, hook/stage/direction metadata, and provides both Ethernet-frame and L3-only classifiers. Its optional AF_PACKET sampler can aggregate headers into protocol counts, top talkers, and hot ports, or stream packet metadata through a callback, without storing payload.

`lt_flow` provides a bounded 5-tuple flow table with hook/stage metadata, packet/byte counters, TCP flag summaries, idle expiry, and Top-N extraction. `lt_proto` performs transient metadata parsing for DNS, HTTP request lines, and TLS ClientHello SNI/ALPN/version; callers store only the parsed audit summary, not the original payload.

`lt_nflog` receives NFLOG packets through netlink, parses group, prefix, input/output ifindex, hook/stage hints, payload snaplen, and fills `lt_packet_info_t` using the L3 classifier. `lt_nft` builds and runs managed nftables audit scripts through `posix_spawnp("nft")` with no shell. The managed table is `inet netaudit`; install rules are non-terminating `log group ... snaplen ...` rules for INPUT/FORWARD pre/post observation and do not change verdicts.

`lt_addr` parses host:port strings, IPv4 CIDR ranges, comma/range port lists, private IPv4 classification, and reverse-DNS names. `lt_dns` builds and parses RFC 1035 DNS messages, parses a single question for DNS server use, builds simple answer/error responses, exchanges raw UDP/TCP DNS messages with upstream servers, and can query A/AAAA/CNAME/MX/TXT/NS/PTR/SRV records. `lt_icmp` exposes checksum and single echo helpers; raw socket permission failures return `-EACCES`.

`lt_connect` measures nonblocking TCP connect timing with DNS/connect/total durations and local/peer address text. `lt_http_client` provides HTTP/1.1 GET/HEAD timing, plain-HTTP body fetch for blocklists, DNS/connect/TTFB/total metrics, and response limits; HTTPS support is compiled only with `NETPROBE_ENABLE_OPENSSL=ON`. `lt_tls` provides optional OpenSSL-backed TLS handshake/certificate summaries, otherwise returning `-ENOTSUP`. `lt_trace` currently exposes method parsing and structured unavailable traceroute results. `lt_probe` stores common probe result metadata, JSON result payloads, and a bounded history ring for CLI/Web tools.

`lt_nft` also provides an `adfilterd` DNS redirect script builder/runner. The managed table is `inet adfilterd`; install rules redirect LAN UDP/TCP port 53 to the configured local DNS port and can optionally reject TCP/853 for DoT. Scripts are executed with `posix_spawnp("nft")` and no shell.

## Host, Process, And Metrics Helpers

`lt_host` provides Linux `/proc` and sysfs collectors for system dashboards. It parses `/proc/stat`, `/proc/meminfo`, `/proc/loadavg`, `/proc/uptime`, `/proc/vmstat`, `/proc/diskstats`, `/proc/pressure/*`, `/proc/sys/fs/file-nr`, entropy, `/etc/os-release`, mount/statvfs data, and thermal sensors. `lt_host_collect` fills one bounded `lt_host_snapshot_t`; missing files or permissions leave the corresponding fields unavailable rather than aborting the entire snapshot.

`lt_proc` enumerates `/proc/[pid]` and collects PID, PPID, UID, state, comm/cmdline, thread count, fd count, CPU jiffies, RSS/VSZ, IO bytes, OOM score, and cgroup path. It includes fixture-friendly parsers for `stat`, `status`, `io`, and `cgroup`, plus top-N sorting by CPU jiffies, memory, IO bytes, fd count, or PID. Processes that disappear during enumeration are skipped.

`lt_metrics` is a small Prometheus text exposition builder. It appends HELP/TYPE/sample/counter lines, escapes label values, and rejects non-finite gauge values. It is intentionally string-builder oriented so daemon tools can keep their own schema while sharing safe formatting rules.

## netdashd

`netdashd` is a Linux network monitoring dashboard built on libtools:

```sh
netdashd serve --bind 127.0.0.1 --port 8088
netdashd serve --bind 0.0.0.0 --port 8088 --sample-ms 1000 --history 300 --packet-sample on
netdashd serve --config ./netdashd.conf
```

REST API:

- `GET /` and `GET /assets/*`: static browser dashboard.
- `GET /api/health`: service name, version, interface count, sample interval, and capabilities.
- `GET /api/snapshot`: full dashboard snapshot with interfaces, rates, protocol counters, sockstat, softnet, conntrack, packet sample, and alerts.
- `GET /api/interfaces`: filtered interface list.
- `GET /api/interfaces/{name}`: interface detail.
- `GET /api/history?iface=&metric=&seconds=`: time series for `rx_bps`, `tx_bps`, `rx_pps`, or `tx_pps`.
- `GET /api/connections`: TCP/UDP/Unix socket summary from `/proc/net/*`.
- `GET /api/processes`: top processes by socket file descriptors.
- `GET /api/conntrack`: conntrack count/max and optional protocol distribution.
- `GET /api/packet-sample`: optional AF_PACKET header sample summary.

WebSocket endpoint:

- `GET /ws/metrics`
- Client events: `hello`, `set_filter`, `set_view`, `ping`.
- Server events: `snapshot`, `pong`, `error`.

Configuration keys include `bind`, `port`, `sample_ms`, `history_seconds`, `include_ifaces`, `exclude_ifaces`, `packet_sample`, `packet_ifaces`, and `top_n`. v1 defaults to loopback binding, ignores `lo`, keeps a 300 second history, and leaves packet sampling off unless explicitly enabled. TLS, remote multi-device collection, persistent metrics storage, and Prometheus scrape output are left for later iterations.

## netprobe

`netprobe` is an active network probing toolbox built on libtools:

```sh
netprobe ping TARGET --count 5 --method icmp|tcp --port 443 --json
netprobe trace TARGET --method udp|icmp|tcp --port 443 --max-hops 30
netprobe dns NAME --type A --server 1.1.1.1 --tcp --json
netprobe tcp HOST:PORT --count 3 --timeout 1000 --banner --json
netprobe udp HOST:PORT --payload hex:010203 --timeout 1000 --json
netprobe http URL --method GET --body-limit 4096 --json
netprobe tls HOST:PORT --sni NAME --alpn h2,http/1.1 --json
netprobe scan TARGET --ports 1-1024,8080 --connect-timeout 800 --json
netprobe rdns IP --server 1.1.1.1 --json
netprobe whois NAME --server whois.iana.org --body-limit 8192 --json
netprobe perf server --bind 0.0.0.0 --port 8099
netprobe perf client HOST --port 8099 --duration 10 --json
netprobe serve --bind 127.0.0.1 --port 8089 --token off|auto|TOKEN
```

REST API:

- `GET /` and `GET /assets/*`: static browser workbench.
- `GET /api/health`: service name, version, history count, start time, and capabilities.
- `GET /api/capabilities`: supported probe types and build-dependent TLS/HTTPS availability.
- `POST /api/probes`: run a synchronous probe with JSON fields `type`, `target`, and optional `options`.
- `GET /api/probes`: bounded recent probe history.
- `GET /api/probes/{id}`: full stored result by ID.
- `POST /api/probes/{id}/cancel`: reports that v1 synchronous probes cannot be cancelled after completion.
- `POST /api/perf/server/start` and `/stop`: reserved for Web-managed perf; v1 uses CLI perf server/client.
- `GET /api/presets`: UI-friendly default probe presets.

WebSocket endpoint:

- `GET /ws/probes?token=...`
- Client events: `hello`, `start_probe`, `cancel_probe`, `subscribe`, `ping`.
- Server events: `probe_started`, `probe_progress`, `probe_result`, `probe_error`, `probe_cancelled`, `pong`.

All probe results share the `lt_probe_result_t` JSON envelope: `id`, `type`, `target`, `started_ms`, `finished_ms`, `status`, `error_code`, `error_message`, `capability_status`, and type-specific `result`. Raw ICMP and some trace/PMTU methods require privileges and may return `unavailable`; OpenSSL is optional and only required for deep HTTPS/TLS diagnostics. WHOIS uses TCP/43 with a bounded response body and defaults to `whois.iana.org`.

## netaudit

`netaudit` is an INPUT/FORWARD traffic audit toolbox built on libtools:

```sh
netaudit serve --bind 127.0.0.1 --port 8092
netaudit serve --bind 127.0.0.1 --port 8092 --capture both --audit-hook auto
netaudit watch --iface eth0 --json
netaudit hook status --group-base 240 --snaplen 192
netaudit hook install --group-base 240 --snaplen 192
netaudit hook remove --group-base 240 --snaplen 192
netaudit report --format json|html --output audit.html
```

Collection modes:

- `--capture packet`: default AF_PACKET header sampling. It is lightweight and works as a side-channel capture source, but cannot precisely label firewall chain stages.
- `--capture nflog`: read managed NFLOG groups only.
- `--capture both --audit-hook auto`: install/read nftables NFLOG audit hooks for INPUT/FORWARD pre/post labeling while also keeping AF_PACKET sampling available.
- `watch`: foreground AF_PACKET sampler for quick CLI observation; it prints one snapshot per second and does not install nftables hooks.

REST API:

- `GET /` and `GET /assets/*`: static browser audit dashboard.
- `GET /api/health`: service name, version, start time, packet/flow/event/finding counts, and capability names.
- `GET /api/capabilities`: capability metadata including AF_PACKET, NFLOG, nft hook, protocol parsers, and report formats.
- `GET /api/snapshot`: full current snapshot with counts, hook/protocol breakdown, top flows, recent events, and findings.
- `GET /api/flows?hook=&limit=`: current flow table, optionally filtered by `packet`, `input`, `forward`, or `all`.
- `GET /api/events?severity=&limit=`: recent events at or above `info`, `low`, `medium`, `high`, or `critical`.
- `GET /api/findings`: de-duplicated finding list.
- `GET /api/history`: v1 returns the current snapshot shape for dashboard compatibility.
- `GET /api/hooks/status`: server-side hook state, NFLOG mode, group base, snaplen, and status text.
- `POST /api/hooks/install`: run the managed nftables install script.
- `POST /api/hooks/remove`: remove the managed `inet netaudit` table.
- `GET /api/report?format=json|html`: short in-memory audit report.

WebSocket endpoint:

- `GET /ws/audit?token=...`
- Client events: `hello`, `set_filter`, `set_view`, `ping`.
- Server events: `snapshot`, `pong`, `error`.

v1 WebSocket streaming uses full `snapshot` messages on the sample timer and when clients send `hello`, `set_filter`, or `set_view`. Fine-grained `flow_update`, `event`, `finding`, or `hook_status` messages can be added later without changing the REST snapshot schema.

Event schema includes `id`, `time_ms`, `severity`, `hook`, `stage`, `rule`, `title`, `flow_key`, `evidence`, `recommendation`, and optional protocol summary. Finding schema includes `id`, `severity`, `title`, `hook`, `rule`, `flow_key`, `first_seen_ms`, `last_seen_ms`, `count`, `evidence`, `recommendation`, and `confidence`.

Security and limits:

- Default bind is `127.0.0.1:8092`; binding `0.0.0.0` or `::` without an explicit token automatically enables a generated admin token.
- Token-protected REST/WS requests accept `X-Netaudit-Token` or `?token=`.
- AF_PACKET requires `CAP_NET_RAW`; NFLOG and nft hook management require root or `CAP_NET_ADMIN`. Missing privileges degrade to unavailable capture sources rather than changing firewall policy.
- The managed nftables table is `inet netaudit`, with group base default `240` and snaplen default `192`. Rules are audit-only log rules and do not accept, drop, or reject traffic.
- The daemon keeps bounded in-memory flow, event, finding, HTTP, and WebSocket buffers. It stores parsed metadata only; no full payload, PCAP export, blocking policy, IDS rule language, vulnerability scan, or long-term database is included in v1.

## adfilterd

`adfilterd` is a DNS sinkhole ad/tracker filtering daemon for routers and gateways:

```sh
adfilterd serve --dns-bind 127.0.0.1 --dns-port 5353 --web-bind 127.0.0.1 --web-port 8093
adfilterd serve --mode gateway --dns-bind 0.0.0.0 --dns-port 53 --web-bind 127.0.0.1 --web-port 8093
adfilterd test ads.example.com --rule '||example.com^'
adfilterd update-lists --list http://host/blocklist.txt
adfilterd nft install|remove|status --lan-if br-lan --redirect-port 53 --block-dot
```

DNS behavior:

- UDP and TCP DNS listeners parse one question per query and return `0.0.0.0` / `::` for blocked A/AAAA records by default.
- Block modes are `null-ip`, `nxdomain`, and `refused`; v1 defaults to `null-ip` with a 60 second block TTL.
- Unmatched queries are forwarded to the configured upstream or `/etc/resolv.conf`; responses are cached briefly in memory.
- Supported rule inputs include hosts files, bare domains, suffix/wildcard domains, `||domain^`, and `@@||domain^` allow rules. Allow rules win over block rules.

REST API:

- `GET /` and `GET /assets/*`: static browser dashboard.
- `GET /api/health`: service name, version, start time, query count, and capabilities.
- `GET /api/status`: full snapshot with stats, list state, and recent query log.
- `GET /api/stats`: query counters and rule statistics.
- `GET /api/query-log?limit=`: newest DNS decisions.
- `GET /api/rules`: rule counters.
- `POST /api/rules`: add a rule with JSON fields `rule` and optional `source`.
- `DELETE /api/rules`: clear in-memory rules.
- `GET /api/lists`: configured blocklists.
- `POST /api/lists`: add a list with JSON fields `name`, `url`, and optional `enabled`.
- `POST /api/lists/update`: fetch enabled plain-HTTP lists and add parsed rules.
- `POST /api/test`: evaluate a domain with JSON field `domain`.
- `GET /api/cache` and `POST /api/cache/flush`: inspect or clear DNS response cache.
- `GET /api/router/status`: return the managed nftables status command.
- `POST /api/router/nft/install` and `/remove`: run managed DNS redirect scripts.

WebSocket endpoint:

- `GET /ws/events?token=...`
- Client events: `hello`, `set_filter`, `ping`.
- Server events: `snapshot`, `pong`, `error`.

Security and limits:

- Default Web bind is `127.0.0.1:8093`; binding `0.0.0.0` or `::` without an explicit token enables an auto-generated admin token.
- Default DNS bind is `127.0.0.1:5353` to avoid accidental port 53 takeover during development.
- Token-protected REST/WS requests accept `X-Adfilterd-Token` or `?token=`.
- `adfilterd nft install` manages only `inet adfilterd`; it redirects DNS and optionally rejects TCP/853, but it does not install broad firewall policy.
- DNS filtering cannot inspect encrypted DoH, cannot remove page elements, and cannot distinguish same-domain ad paths. v1 does not include TLS MITM, HTTP proxying, browser extensions, or long-term persistent storage.

## smscodec

`smscodec` is an SMS PDU codec workbench built on libtools:

```sh
smscodec decode-pdu HEX --json
smscodec encode-submit --to +1234567890 --text "hello" --alphabet auto --json
smscodec encode-submit --to +1234567890 --text "你好" --smsc +8613800755500 --alphabet ucs2 --json
smscodec encode-text --text "hello ^{}[]\\~|€" --alphabet gsm7 --json
smscodec segment --text "你好" --alphabet auto --json
smscodec at-cmgs --to +1234567890 --text "hello"
smscodec serve --bind 127.0.0.1 --port 8094 --token off|auto|TOKEN
```

REST API:

- `GET /` and `GET /assets/*`: static browser codec workbench.
- `GET /api/health`: service name, version, and status.
- `GET /api/capabilities`: supported codec capabilities.
- `POST /api/decode-pdu`: decode JSON field `pdu_hex` or `hex`.
- `POST /api/encode-submit`: encode JSON fields `to`, `text`, optional `smsc`, `alphabet`, and `status_report`.
- `POST /api/at-cmgs`: return `AT+CMGF=0`, `AT+CMGS=<tpdu_length>`, PDU hex, and `Ctrl-Z` terminator guidance.
- `POST /api/encode-text`: encode JSON fields `text` and optional `alphabet`.
- `POST /api/segment`: estimate SMS alphabet, units, segments, single-message limit, and concatenated-message limit.

Behavior:

- `alphabet=auto` chooses GSM7 when all characters are representable in the GSM default or extension table; otherwise it chooses UCS2/UTF-16BE.
- SMS-SUBMIT encoding returns both full PDU bytes and TPDU length. The TPDU length is the value expected by `AT+CMGS`.
- SMS-DELIVER/SUBMIT decoding reports SMSC, sender or recipient, PID, DCS, timestamp when present, UDH concatenation metadata, raw user data hex, and decoded text.
- Web defaults to `127.0.0.1:8094`; token-protected REST requests accept `X-Smscodec-Token` or `?token=`.
- v1 is an offline codec. It does not send messages, open modem serial ports, manage SIM inboxes, implement SMPP, RCS, MMS, full CBS, WAP Push, or EMS.

## sysdashd

`sysdashd` is a local Linux system resource dashboard built on libtools:

```sh
sysdashd serve --bind 127.0.0.1 --port 8095 --sample-ms 1000 --history 600 --token off|auto|TOKEN
sysdashd snapshot --json
sysdashd top --sort cpu|mem|io|fd --limit 20 --interval 1000
sysdashd ps --pid PID --json
sysdashd metrics
```

REST API:

- `GET /` and `GET /assets/*`: static browser dashboard.
- `GET /api/health`: service name, version, sample interval, history window, process count, token mode, and capabilities.
- `GET /api/snapshot`: full dashboard snapshot with host, overview, CPU/load/vmstat, memory/swap, fd/entropy, disks, filesystems, processes, cgroups, sensors, PSI, network summary, and alerts.
- `GET /api/cpu`: CPU/load/vmstat detail.
- `GET /api/memory`: memory, swap, cache, dirty, slab, and commit detail.
- `GET /api/disks`: disk IO counters and derived read/write Bps, IOPS, and utilization.
- `GET /api/filesystems`: statvfs-backed filesystem capacity and inode usage.
- `GET /api/processes?sort=&limit=`: top processes sorted by `cpu`, `mem`, `io`, `fd`, or `pid`.
- `GET /api/processes/{pid}`: one process snapshot from the latest sample.
- `GET /api/cgroups`: cgroup path aggregation by process count, threads, RSS, CPU percent, and IO rate.
- `GET /api/sensors`: thermal sensor values when sysfs exposes them.
- `GET /api/pressure`: CPU, memory, and IO PSI data.
- `GET /api/alerts`: current threshold findings.
- `GET /api/history?metric=&resource=&seconds=`: fixed-window time series for `cpu_pct`, `mem_pct`, `swap_pct`, `load1`, `net_rx_bps`, `net_tx_bps`, `disk_read_bps`, or `disk_write_bps`.
- `GET /metrics`: Prometheus text exposition.

WebSocket endpoint:

- `GET /ws/metrics?token=...`
- Client events: `hello`, `set_filter`, `set_view`, `ping`.
- Server events: `snapshot`, `pong`, `error`.

Configuration keys include `bind`, `port`, `token`, `sample_ms`, `history_seconds`, `top_n`, include/exclude globs for disks, mounts, processes, and cgroups, plus warning thresholds for CPU, memory, swap, filesystem space, inode usage, load per CPU, PSI, and temperature. Default Web bind is `127.0.0.1:8095`; binding a non-loopback address without an explicit token auto-generates an admin token. Token-protected REST/WS/metrics requests accept `X-Sysdashd-Token` or `?token=`.

v1 is read-only local monitoring. It does not modify sysctl, kill processes, clean disks, manage systemd units, collect remote nodes, keep a long-term database, use eBPF/perf, query SMART, or expose GPU vendor-specific metrics. Network data is intentionally a summary; deep network dashboards remain the role of `netdashd`.

## Pub/Sub, SSE, And HTTP Client Helpers

`lt_pubsub` is a small, I/O-agnostic topic fan-out table for single-threaded event loops. Subscribers register a callback against a topic name; publishers broadcast a payload to every subscriber of a topic. The module knows nothing about websockets, SSE, or file descriptors — callers wire the subscriber callback to whatever delivery mechanism they use. `lt_pubsub_subscribe` returns a positive subscription id usable with `lt_pubsub_unsubscribe`; `lt_pubsub_publish` walks the active subscribers and invokes each callback (unsubscribes performed mid-publish are deferred, so iteration stays safe); `lt_pubsub_gc` reclaims topics with no live subscribers.

`lt_sse` builds Server-Sent Events (`text/event-stream`) frames on top of an `lt_buf_t`. `lt_sse_append_headers` writes the SSE response headers (status, content type, cache control); `lt_sse_append_event` / `lt_sse_append_event_n` append one event frame (event/id/data fields, multi-line data split into multiple `data:` lines, binary-safe variant available); `lt_sse_append_heartbeat` writes a comment frame to keep idle connections alive through proxies.

`lt_http_client` now supports request bodies in addition to the original GET/HEAD timing API. `lt_http_client_request_with_body` takes an optional body, content type, optional response body capture, and timeout; the original `lt_http_client_request` delegates to it with a NULL body for backward compatibility. `lt_http_client_post` is a convenience wrapper that returns the response body and treats 2xx/3xx as success.

## ntfyd

`ntfyd` is an HTTP pub/sub notification relay built on libtools, modeled on the core semantics of ntfy.sh. Scripts publish messages to a topic via a single HTTP POST; phone apps or browsers subscribe via a WebSocket long connection and receive pushes in real time. The device needs no push certificate and no outbound internet — the subscriber initiates the long connection to the device.

```sh
ntfyd serve --bind 127.0.0.1 --port 8096 --auth off|token|auto
ntfyd serve --bind 0.0.0.0 --port 8096 --auth token --upstream https://ntfy.sh/my-prefix
ntfyd publish  TOPIC [--server URL] [--token TOKEN] [--title T] [--priority P] [--tags T] [BODY]
ntfyd subscribe TOPIC [--server URL] [--token TOKEN]
ntfyd topic create TOPIC [--server URL] [--admin-token TOKEN]
ntfyd topic list   [--server URL] [--admin-token TOKEN]
```

REST API:

- `GET /` and `GET /assets/*`: static browser UI (subscribe page).
- `GET /api/health`: service name, version, host, port, topic count, upstream.
- `GET /api/topics`: topic list with publish/subscribe tokens (admin-gated when bound non-loopback).
- `POST /api/topics`: create a topic; returns `name`, `publish_token`, `subscribe_token`.
- `POST /{topic}`: publish a message. Body becomes the notification text. Optional headers: `Title`, `Priority` (`default|high|max`), `Tags`. Auth: `X-Ntfyd-Token` header, `?token=` query, or `Authorization: Bearer <token>` with the topic's publish token.
- `GET /{topic}.json?token=`: one-shot backlog fetch (newest first) with the subscribe token.

WebSocket endpoint:

- `GET /ws/{topic}?token=SUBSCRIBE_TOKEN`
- On connect the server delivers a `{"event":"backlog","messages":[...]}` frame (recent messages, newest first), then streams each new published message as a JSON object: `id`, `time`, `priority`, `title`, `tags`, `body`.
- Client frames: `ping` (server replies `pong`); v1 has no inbound publish semantics over WS.

Each topic owns two independent tokens: `publish_token` (held by scripts) and `subscribe_token` (held by subscribers). They are not interchangeable — a leaked subscribe token cannot inject messages. `--auth off` disables all checks for local testing; `--auth token` enforces both; binding a non-loopback address without an explicit admin token auto-generates one for `/api/*`.

Upstream forwarding (`--upstream URL`) POSTs a copy of each published message to a public ntfy.sh instance or another ntfyd, executed in a forked child so the publish path is never blocked. Messages are kept in an in-memory ring per topic (default 64 newest) and replayed to reconnecting subscribers.

Security and limits:

- Default bind is `127.0.0.1:8096`; binding `0.0.0.0` or `::` without an explicit token enables an auto-generated admin token.
- Per-topic token-bucket rate limiting (default 60 messages/minute) protects against runaway scripts; excess publishes return HTTP 429.
- v1 does not include accounts, ACLs, on-disk persistence, email/SMS/webhook forwarding, attachment uploads, or built-in TLS. Public TLS is expected to be terminated by a reverse proxy (Caddy/nginx).
