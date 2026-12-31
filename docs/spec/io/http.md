# HTTP Client (`nt_http`)

The HTTP client the resource registry loads packs with; a game may use it for its own requests. Covers requests,
timeouts, results and the differences between the web and native backends.

Related: [Async Loading](../assets/async-loading.md), [Frame Lifecycle](../runtime/frame-lifecycle.md), [Module Layout](../core/module-layout.md)

## Requests

`engine/http` is a general HTTP client (swappable: web `fetch()` / native libcurl
multi / stub). Without `NT_HTTP_CURL=ON` (the presets set it) every native request FAILs. `nt_http_request(url)` is the GET shorthand;
`nt_http_request_ex(url, opts)` adds method, body (copied at call time),
request-header pairs, an optional `content_type` (defaulted to
`application/octet-stream` when a body is present and no Content-Type pair was
given), `timeout_ms` and `idle_timeout_ms`. A body on GET/HEAD is asserted out, as are the
fetch()-forbidden methods CONNECT/TRACE/TRACK — backends would diverge
otherwise. DELETE, GET, HEAD, OPTIONS, POST and PUT are upper-cased; other methods go as written, and
one that is not an HTTP token asserts.

`NT_HTTP_MAX_REQUESTS` (8) slots serve all requests. A request holds its slot until `nt_http_free`, which also
cancels it while in flight; its handle then reads NONE.

## Timeouts

`timeout_ms` limits the whole request. `idle_timeout_ms` instead limits how long
`nt_http_update()` sees no new response-body bytes. Both are per request, default to 0
(disabled) and can be used together. Connection setup counts as idle, so the
engine has no separate connect timeout; libcurl itself gives up after 5 minutes. Only `nt_http_update()` judges idleness,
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

## Reference semantics

The reference is the web backend. `nt_http` behaves like `fetch()`; the
native backend approximates that with libcurl and is NOT byte-identical. The
guarantees both backends share are the ones in this chapter (state semantics,
decoded bytes, transport truncation → FAILED, empty body → `take_data` NULL/0,
progress settling on the decoded size at DONE, method normalization,
copy-at-call ownership). Everything else follows fetch() only approximately;
the known divergences live in the table below. A newly found divergence is
added to the table, with a test where one can reproduce it — it is not a bug unless it breaks a
shared guarantee, and it is not silently "fixed" toward either side unless
parity is cheap.

## States and results

**DONE = a full response arrived with ANY HTTP status** (a 404
body is data, not a transport error) — the caller checks `nt_http_status()`;
**FAILED = transport error, timeout, idle stall, or a body that does not fit** (4 GiB, or no
memory); a status may still be recorded.
`nt_http_response_headers()` returns `"name: value\n"` lines with lowercased names, valid
until `nt_http_free`/`nt_http_shutdown`. `nt_http_update()` advances
transfers. The game calls it once per frame, before `nt_resource_step` (see
[frame lifecycle](../runtime/frame-lifecycle.md)). One call serves every request, pack loads included.
Nothing else calls it: without it a request stays in flight and a pack opened by URL stays LOADING with no error.

Connections are kept alive and reused across requests, as `fetch()` does. A
request sent on a reused connection that the server closed before any response
arrived may be sent again on a new connection, on both backends; an endpoint that
must not act twice needs its own request id.

Both backends follow redirects (303 → GET on both; a GET/HEAD request keeps
its method) and negotiate compression,
handing the caller DECODED bytes — the browser's `fetch()` transparently, the
native backend via `CURLOPT_ACCEPT_ENCODING` with curl's gzip/deflate decoders
(vendored `deps/zlib`, native exe only).

## Web/native divergences

| Area | Web (reference) | Native (libcurl) |
| --- | --- | --- |
| 301/302 of a bodied non-POST (PUT/PATCH+body) | keeps method and body | re-issues as GET (`CURLFOLLOW_OBEYCODE`: anything sent via POSTFIELDS is curl POST mode) |
| gzip stream cut short, with a Content-Length that matches | fetch FAILs (`ERR_CONTENT_DECODING_FAILED`) | tolerated: DONE with partial decoded bytes. Damaged data or a wrong CRC FAILs here too |
| Response header block shape | duplicates combined into one `", "`-joined line, names sorted, `Set-Cookie` hidden | wire order, one line per header |
| Request header validation | forbidden names (Host, Cookie, Origin, ...) silently dropped, CORS applies, CR/LF in a value throws → FAILED | no validation; curl drops a header whose value is only spaces or tabs, and Authorization and Cookie after a redirect to another host |
| obs-fold continuation lines (legacy servers) | browser unfolds them | folded line is dropped or emitted as a garbage header line |
| Mid-transfer progress numbers | decoded stream bytes vs raw Content-Length | wire (possibly compressed) bytes |
| Idle judgement after a long frame | the browser may run the frame before queued fetch() handlers, so bytes that already arrived can still count as idle | the update reads the socket, so bytes that already arrived always count as progress |
| Relative URL | resolved against the page URL | no base: `/path` FAILs, and curl takes `dir` of `dir/file` for a host. Pass absolute URLs |
| HTTP cache | the browser's | none |
| Connection pool | browser-managed (about 6 per host on HTTP/1.1, one on HTTP/2) | The vendored build uses HTTP/1.1. The connection cache retains up to `NT_HTTP_MAX_REQUESTS` connections across hosts after transfers complete, so a burst to one host can reuse the previous burst's connections. This is not a hard limit on all open connections: transfers to other hosts may temporarily exceed it. An idle connection is not reused past libcurl's idle limit (`CURLOPT_MAXAGE_CONN`) and closes on a later request or at shutdown. |

Progress numbers are transport-level best effort while DOWNLOADING on both
backends (`total` is 0 until the length is known); at DONE both report `received == total ==` decoded size.

On web, promise handlers never enter wasm: `nt_http_update` copies what they collected. A C fault while delivering
therefore happens inside the game's frame and ends it like any other crash.
