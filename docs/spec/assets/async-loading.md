# Async Loading System

All loading is potentially async on every platform (the web cannot block).
Defines the pack and asset states, the loading flow, rereads of closed packs, the
activation budget and retry with backoff.

Related: [Resource System](resource.md), [Pack Format](ntpack.md), [HTTP Client](../io/http.md), [Platform Architecture](../runtime/platform.md)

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
| `nt_resource_open_url(url, opts)` | web and native | The call makes an [`nt_http`](../io/http.md) request if a slot is free. The game initializes that module first and updates it each frame. Native needs an absolute URL |
| `nt_resource_open_file(path)` | native only: a web build that calls it does not compile | The next `nt_resource_step` reads the whole file through `nt_fs` and blocks meanwhile |

A native program that opens only files links `nt_http_stub`: the registry refers to `nt_http` on every platform.

`nt_resource_pack_progress` reports the transport progress of a request and nothing for a file; once the
pack is READY both numbers are the file size. In flight, `total` is 0 when the server sends no length; on web it may
be less than `received` when the server compresses the file.

## Rereading a closed pack

A closed pack holds or reads its bytes only while a name waits for one of its assets. After
`nt_resource_restore_gpu` such names appear, because their GPU objects are gone: the next step then reads
the pack again, from where the last open took it, with the same options and a fresh count of attempts. A
pack that was FAILED is tried again the same way. Once no name waits, because the assets are created or the
names left, the step frees the bytes or cancels the read with its retries. A pack that no name uses at all is
forgotten.

Opening a pack always reads it from the start, in a new series of attempts; a read still under way
is cancelled.

While names use a pack, each read must return the file first read: its checksum is compared, and the checksum
covers the list, so known offsets still fit. Other bytes, for example after a new deployment, a file that
is gone, or attempts that ran out make the pack FAILED. The created assets stay; the names that wait for the others
report `NT_ASSET_STATE_FAILED` until the pack is read again: by `nt_resource_retry`, by a new open, or by the step
after the next `nt_resource_restore_gpu`.

A changed file is accepted once no name uses the pack: `nt_resource_unload`, then open it again. The calls for
each case are in [Resource System, Model](resource.md#model).

## Asset activation

`nt_resource_step()` creates the assets that names point at, in declaration order of the names,
until the limit of `nt_resource_set_activate_time_budget` runs out. By default there is no limit, and
everything assigned from a READY pack exists after one step; a game that streams while it draws sets
one after the step that follows its first `assign_all`: set earlier, it spreads that load over many
frames. A step attempts at least one asset. One activation is never interrupted. Entries without a name are
never created. The order of the whole step is in
[Resource System](resource.md#resource-step); callbacks follow the
[activator contract](resource.md#activators).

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

Nothing limits a whole attempt: a server that keeps sending a few bytes holds the pack LOADING.

After the last attempt the pack is FAILED with an error log and the game decides: show an error, or
load it again with `nt_resource_retry`.

Nothing is repeated when it cannot help, and the pack is FAILED at once:

- a 4xx status: the server has no such file, or refuses it. 408 and 429 mean "later" and are retried;
- rejected bytes: not a pack, a wrong checksum, another file on a reread;
- a file that is missing, unreadable or empty.

[Rereads](#rereading-a-closed-pack) follow the same numbers. `max_attempts` 0 lifts only the count of
attempts, not the cases above.

`nt_http` runs `NT_HTTP_MAX_REQUESTS` requests at a time. A pack that finds no free slot stays LOADING and tries again
every `retry_delay_ms`; that is not an attempt, so one step may open or reread more packs than there are slots.

## Memory

While a pack of size P arrives over HTTP, transport may hold about 2P for a short time: on web the JS chunks and their
WASM copy, on native a buffer that grows by doubling and keeps its spare room while the pack is resident. A file takes
P, and an open pack keeps it.

Fonts and BLOBs copy their bytes, so until the close both the pack and the copies are in memory. A font fill that merges
temporarily holds the caller's bytes, the font's old copy and the merged one.
