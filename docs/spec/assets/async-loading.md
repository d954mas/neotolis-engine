# Async Loading System

All loading is potentially async on every platform (the web cannot block).
Defines the pack and asset states, the loading flow, rereads of closed packs, the
`nt_http` contract, the activation budget and retry with backoff.

Related: [Resource System](resource.md), [Pack Format](ntpack.md), [Platform Architecture](../runtime/platform.md)

## Overview

On the web, all data loading is asynchronous. `fetch()` returns a Promise. The main thread cannot be blocked. Loading must be non-blocking and integrated into the frame loop.

The same async contract applies to all platforms for consistency — desktop implementations may complete instantly but the API contract remains "potentially async."

## Readiness

`NT_PACK_STATE_READY` means that the pack's list is known and its bytes are resident: the game may
assign. It says nothing about assets: they are created after the game assigns them, over one or more
steps. Wait for `nt_resource_is_ready` of the names a scene needs.

A pack becomes FAILED when its attempts ran out or the bytes are not this pack. An asset is FAILED
when its activator refused it, or while it waits for the bytes of a FAILED pack.

## Loading flow

```text
pack = nt_resource_open(path)       → request starts, LOADING
nt_resource_step, some frames later → takes the bytes, reads the list, READY
nt_resource_assign_all(pack)        → names point at the entries (game code)
nt_resource_step                    → creates the assets, names show them
nt_resource_close(pack)             → bytes go once the assigned assets are created
```

The path is a URL for `nt_http` on web, where relative paths resolve against the page, and a
file for `nt_fs` on native; the game initializes `nt_http` and, on native, `nt_fs`: a request without it asserts. To load a pack over the network on native, download it with `nt_http` and
hand the bytes over with `nt_resource_open_memory`.

`nt_resource_pack_progress` reports transport progress on web, ends at the file size, and stays 0 on native.

## Rereading a closed pack

A closed pack has no bytes. When a name needs one of its assets that has no object, which happens
after a context loss, the step reads the same path again and frees the bytes once the assets are
created. A pack never has two requests: opening a pack that is being reread joins that request and
its series of attempts. If
no name waits for the bytes any more, the reread still finishes, retries included, and the bytes are
freed on arrival. A pack that no name uses at all is forgotten together with its request.

A reread must return the file first read: its checksum is compared, and the checksum covers the list,
so known offsets still fit. Other bytes, for example after a new deployment, or
attempts that ran out make the pack FAILED. The created assets stay; the names that wait for the others
report `NT_ASSET_STATE_FAILED`, which a game watches after a loss, until the pack is opened again.

To try again, close the pack if it is still open, then open it and close it: once the bytes arrive, the
names that waited fill in without another assign. `nt_resource_restore_gpu` starts another reread too.

A changed file is accepted once no name uses the pack: the game calls `nt_resource_clear_all`,
`nt_resource_close` if the pack is open, and `nt_resource_open` in one frame. If a request for the pack is
still in flight, the open joins it and may get the old file. `nt_resource_open_memory` checks its bytes inside
the call, so other bytes under the same id need a step before it.

## HTTP requests — nt_http contract

`engine/http` is a general HTTP client (swappable: web `fetch()` / native libcurl
multi / stub). `nt_http_request(url)` is the GET shorthand;
`nt_http_request_ex(url, opts)` adds method, body (copied at call time),
request-header pairs, an optional `content_type` (defaulted to
`application/octet-stream` when a body is present and no Content-Type pair was
given), `timeout_ms` and `idle_timeout_ms`. A body on GET/HEAD is asserted out, as are the
fetch()-forbidden methods CONNECT/TRACE/TRACK — backends would diverge
otherwise.

`timeout_ms` limits the whole request. `idle_timeout_ms` instead limits how long
`nt_http_update()` sees no new response-body bytes. Both are per request, default to 0
(disabled) and can be used together. Connection setup counts as idle, so the
engine has no separate connect timeout. Only `nt_http_update()` judges idleness,
right after the backend update: the clock starts on the first update after the request is issued and
restarts whenever the received byte count changes. Headers alone do not restart
it; upload and server think time count as idle. Whatever the backend has taken
by that update counts as progress, including bytes or a completion that arrived
during a long frame (see the divergence table for web). A request with no new
bytes for the limit becomes FAILED in that update, without a status or response
headers; the log includes the full URL, received bytes and threshold. A frame gap longer than the limit still fails a
request that had nothing new by then, including after a suspended page resumes;
the caller's retry handles that. Progress counts the same bytes as
`nt_http_progress()`: wire bytes on native, decoded bytes on web.

**Reference semantics: the web backend.** `nt_http` behaves like `fetch()`; the
native backend approximates that with libcurl and is NOT byte-identical. The
guarantees both backends share are the ones in this chapter (state semantics,
decoded bytes, transport truncation → FAILED, empty body → `take_data` NULL/0,
progress settling on the decoded size at DONE, method normalization,
copy-at-call ownership). Everything else follows fetch() only approximately;
the known divergences live in the table below. A newly found divergence is
added to the table and pinned by a test — it is not a bug unless it breaks a
shared guarantee, and it is not silently "fixed" toward either side unless
parity is cheap.

State semantics: **DONE = a full response arrived with ANY HTTP status** (a 404
body is data, not a transport error) — the caller checks `nt_http_status()`;
**FAILED = transport error, timeout, idle stall or cancel** (a status may still be recorded).
`nt_http_response_headers()` returns lowercased `"name: value\n"` lines, valid
until `nt_http_free`/`nt_http_shutdown`. `nt_http_update()` advances
transfers on native and web (no-op on stub) — call it once per frame while requests are in
flight; `nt_resource_step()` calls it too, and the pump is global, so it
advances the game's own requests as well (see
[frame lifecycle](../runtime/frame-lifecycle.md)).

Connections are kept alive and reused across requests, as `fetch()` does. A
request sent on a reused connection that the server closed before any response
arrived may be sent again on a new connection, on both backends; an endpoint that
must not act twice needs its own request id.

The pack loader treats a non-2xx status and a 2xx response with an empty body as
load failures (normal retry policy applies).

Both backends follow redirects (303 → GET on both; a GET/HEAD request keeps
its method) and negotiate compression,
handing the caller DECODED bytes — the browser's `fetch()` transparently, the
native backend via `CURLOPT_ACCEPT_ENCODING` with curl's gzip/deflate decoders
(vendored `deps/zlib`, native exe only).

### Web/native divergences (canonical list)

| Area | Web (reference) | Native (libcurl) |
| --- | --- | --- |
| 301/302 of a bodied non-POST (PUT/PATCH+body) | keeps method and body | re-issues as GET (`CURLFOLLOW_OBEYCODE`: anything sent via POSTFIELDS is curl POST mode) |
| Corrupt gzip that still satisfies Content-Length | fetch FAILs (`ERR_CONTENT_DECODING_FAILED`) | tolerated: DONE with partial decoded bytes (curl upstream behavior for broken servers) |
| Response header block shape | duplicates combined into one `", "`-joined line, names sorted, `Set-Cookie` hidden | wire order, one line per header |
| Request header validation | forbidden names (Host, Cookie, Origin, ...) silently dropped, CORS applies, CR/LF in a value throws → FAILED | sent verbatim, no validation |
| obs-fold continuation lines (legacy servers) | browser unfolds them | folded line is dropped or emitted as a garbage header line |
| Mid-transfer progress numbers | decoded stream bytes vs raw Content-Length | wire (possibly compressed) bytes |
| Idle judgement after a long frame | the browser may run the frame before queued fetch() handlers, so bytes that already arrived can still count as idle | the update reads the socket, so bytes that already arrived always count as progress |
| Relative URL (`"/path"`) | resolved against the page origin | no base URL — the request FAILs |
| Connection pool | browser-managed (about 6 per host on HTTP/1.1, one on HTTP/2) | The vendored build uses HTTP/1.1. The connection cache retains up to `NT_HTTP_MAX_REQUESTS` connections across hosts after transfers complete, so a burst to one host can reuse the previous burst's connections. This is not a hard limit on all open connections: transfers to other hosts may temporarily exceed it. An idle connection is not reused past libcurl's idle limit (`CURLOPT_MAXAGE_CONN`) and closes on a later request or at shutdown. |

Progress numbers are transport-level best effort while DOWNLOADING on both
backends; at DONE both report `received == total ==` decoded size.

Web bridge (EM_JS in `engine/http/web/nt_http_web.c`, all called from C):

```c
// Starts fetch(); request parameters read from the slot
void nt_http_web_fetch(int slot, const char *url, const char *method,
                       const uint8_t *body, int body_size, const char *headers,
                       int headers_size, int timeout_ms);
// out: received, total, status, header block size with its NUL (0 = none yet);
// returns the nt_http_state_t
int nt_http_web_poll(int slot, uint32_t *out);
// Copies the body and header block into C buffers (NULL drops), drops the record
void nt_http_web_take(int slot, uint8_t *data, char *hdrs);
void nt_http_web_cancel(int slot);
```

Promise handlers only fill a JS record per slot; wasm is never entered from
them. `nt_http_update()` polls the in-flight slots, allocates the body and
header buffers in C and takes the JS record. A C fault while delivering
therefore happens inside the game's frame: it escapes the requestAnimationFrame
callback, which stops the frame loop like any other crash, and reaches the
window `error` handler, where `nt_crash` records it once initialized. A JS
record lives exactly while its C slot is in flight (take, cancel and shutdown
drop it), so late handlers of a cancelled fetch write only to the dropped
record. The handle generation rejects stale game handles across slot reuse and
shutdown/init.

## Asset activation

`nt_resource_step()` creates the assets that names point at, in declaration order of the names,
until the limit of `nt_resource_set_activate_time_budget` runs out. By default there is no limit, and
everything assigned from a READY pack exists after one step; a game that streams while it draws sets
one. A step attempts at least one asset. One activation is never interrupted. Entries without a name are
never created. The order of the whole step is in
[Resource System](resource.md#resource-step); callbacks follow the
[callback contract](resource.md#resource-callback-contract).

## Retry policy

A failed attempt (a transport error, a non-2xx status, an empty body, no free I/O slot) is repeated after a
delay that grows by half each time, from 500 ms to 10 s by default. By default attempts never run out: a
player's connection may come back, and a wrong path stays LOADING. `nt_resource_set_retry_policy` changes the
delays and limits the attempts, the first one included; `1` disables retries. After the last attempt the pack is
FAILED with an error log and the game decides: show an error, or close the pack and open it again. Each load and
each reread starts a new series of attempts. Rejected bytes (not a pack, a wrong checksum, another file on a
reread) fail the pack without a retry.

`nt_resource_set_http_idle_timeout(ms)` sets the `idle_timeout_ms` of every HTTP
pack request issued afterwards, retries included (default 0, disabled). A stalled
pack request then fails like any other load failure and follows this policy, so a
stalled pack retries without limit unless the game also bounds `max_attempts`.

## Memory note

For a source pack of size P, the HTTP handoff can temporarily hold about 2P
bytes in transport buffers: JS response chunks plus their WASM copy. The bridge
drops its JS record after copying; garbage collection timing is browser-owned.
This is transport accounting, not a bound on the complete loading peak.

See [resource memory accounting](resource.md#optional-measurements-and-resident-bytes).
