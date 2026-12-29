# Async Loading System

All loading is potentially async on every platform (the web cannot block).
Defines the pack and asset states, the loading flow, rereads of closed packs, the
`nt_http` contract, the activation budget and retry with backoff.

Related: [Resource System](resource.md), [Pack Format](ntpack.md), [Platform Architecture](../runtime/platform.md)

## Readiness

`NT_PACK_STATE_READY` means that the pack's list is known and its bytes are resident: the game may
assign. It says nothing about assets: they are created after the game assigns them, over one or more
steps. Wait for `nt_resource_is_ready` of the names a scene needs.

A pack becomes FAILED when its bytes did not come or are not this pack. An asset is FAILED
when its activator refused it, or while it waits for the bytes of a FAILED pack.

## Loading flow

The calls of a load are in [Resource System, Model](resource.md#model). The game says where a pack comes from; the
engine guesses it neither from the platform nor from the text of the path:

| Call | Where | How |
| --- | --- | --- |
| `nt_resource_open_url(url, opts)` | web and native | A request of `nt_http` leaves at once; the game initializes that module first and updates it each frame. A relative URL resolves against the page; native has no page, so there every attempt fails |
| `nt_resource_open_file(path)` | native only: a web build that calls it does not compile | The next `nt_resource_step` reads the whole file through `nt_fs` and blocks meanwhile |

A native program that opens only files links `nt_http_stub`: the registry refers to `nt_http` on every platform.

`nt_resource_pack_progress` reports the transport progress of a request and nothing for a file; once the
pack is READY both numbers are the file size. In flight, `total` is 0 when the server sends no length, and it may
be less than `received` when the server compresses the file.

## Rereading a closed pack

A closed pack holds or reads its bytes only while a name waits for one of its assets. When a name needs
an asset that has no object, which happens after a context loss, the step reads the pack again from where the last
open took it. Once no name waits, because
the assets are created or the names left, the step frees the bytes or cancels the read with its retries.
A pack that no name uses at all is forgotten.

Opening a pack always reads it from the start, in a new series of attempts; a read still under way
is cancelled.

A reread must return the file first read: its checksum is compared, and the checksum covers the list,
so known offsets still fit. Other bytes, for example after a new deployment, a file that
is gone, or attempts that ran out make the pack FAILED. The created assets stay; the names that wait for the others
report `NT_ASSET_STATE_FAILED`, which a game watches after a loss. The next `nt_resource_restore_gpu` rereads
the pack; how the game retries by itself is in [Resource System, Model](resource.md#model).

A changed file is accepted once no name uses the pack: `nt_resource_unload`, then open it again.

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
`nt_http_response_headers()` returns `"name: value\n"` lines with lowercased names, valid
until `nt_http_free`/`nt_http_shutdown`. `nt_http_update()` advances
transfers. The game calls it once per frame, before `nt_resource_step` (see
[frame lifecycle](../runtime/frame-lifecycle.md)). One call serves every request, pack loads included.
Nothing else calls it: without it a request stays in flight and, on web, a pack stays LOADING with no error.

Connections are kept alive and reused across requests, as `fetch()` does. A
request sent on a reused connection that the server closed before any response
arrived may be sent again on a new connection, on both backends; an endpoint that
must not act twice needs its own request id.

The pack loader treats a non-2xx status and a 2xx response with an empty body as failed attempts
([Retries](#retries)).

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
one after the step that follows its first `assign_all`: set earlier, it spreads that load over many
frames. A step attempts at least one asset. One activation is never interrupted. Entries without a name are
never created. The order of the whole step is in
[Resource System](resource.md#resource-step); callbacks follow the
[callback contract](resource.md#resource-callback-contract).

## Retries

An attempt to load a URL fails on a broken transfer, a stall, a non-2xx status or an empty body. The pack
stays LOADING and asks again after a wait. The game sets the numbers for each URL in `nt_resource_url_options_t`; there are
no built-in values:

| Field | Meaning | 0 |
| --- | --- | --- |
| `max_attempts` | attempts of a load and of each reread, the first one included | no limit |
| `retry_delay_ms` | the wait after the first failed attempt; each next one is twice as long | asserts |
| `max_retry_delay_ms` | the longest wait; equal to `retry_delay_ms`, it makes every wait the same | asserts, as does a value below `retry_delay_ms` |
| `idle_timeout_ms` | an attempt fails after this time without new body bytes | disabled: a stalled server holds the pack LOADING |

After the last attempt the pack is FAILED with an error log and the game decides: show an error, or
[try again](resource.md#model).

Nothing is repeated when it cannot help, and the pack is FAILED at once:

- a 4xx status: the server has no such file, or refuses it. 408 and 429 mean "later" and are retried;
- rejected bytes: not a pack, a wrong checksum, another file on a reread;
- a file that is missing, unreadable or empty.

A reread after a context loss follows the same numbers, with a fresh count. When it gives up, the names that wait for the
pack report `NT_ASSET_STATE_FAILED` and stay without their objects: a game that sets a limit watches for it after a loss
and opens the pack again, a game that never wants to handle it sets 0.

`nt_http` runs `NT_HTTP_MAX_REQUESTS` requests at a time. A pack that finds no free slot stays LOADING and tries again
every `retry_delay_ms`; that is not an attempt, so one step may open or reread more packs than there are slots.

## Memory note

For a source pack of size P, the HTTP handoff can temporarily hold about 2P
bytes in transport buffers: JS response chunks plus their WASM copy. The bridge
drops its JS record after copying; garbage collection timing is browser-owned.
This is transport accounting, not a bound on the complete loading peak.

See [Resource System, Memory](resource.md#memory).
