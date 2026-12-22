# Pack Format (NTPACK)

NTPACK is a custom flat binary pack format: 12-byte header with embedded
manifest, packed asset entries and aligned asset data. No backwards
compatibility — the runtime asserts the exact version and old packs are rebuilt.
Parsing uses direct struct reads; runtime objects own the data they need after
construction.

Related: [Resource System](resource.md), [Async Loading](async-loading.md), [Builder Architecture](../builder/builder.md), [Runtime Formats](runtime-formats.md)

## Design rationale

Custom flat binary format instead of ZIP. Rationale:

- no external library dependency (no miniz in WASM, saves ~15-25KB binary size)
- trivial parsing: direct struct reads, no variable-length header parsing
- borrowed construction input: pointer + offset into loaded blob
- manifest is embedded in header, not a separate file
- HTTP transport compression (gzip/brotli) handles delivery size

## Binary layout

```text
┌──────────────────────────────────────┐
│ NtPackHeader (12 bytes, packed)       │
│   magic: uint32     "NPAK"           │
│   checksum: uint32  ← bytes 8..end   │
│   version: uint16   NT_PACK_VERSION  │
│   asset_count: uint16                │
├──────────────────────────────────────┤
│ NtAssetEntry[0] (20 bytes, packed)    │
│   resource_id: uint64                 │
│   offset: uint32  ← from file start  │
│   size: uint32                        │
│   owner_entry: uint16                 │
│   asset_type: uint8                   │
│   _pad: uint8                         │
├──────────────────────────────────────┤
│ NtAssetEntry[1..N-1]                  │
│   ...                                 │
╞══════════════════════════════════════╡
│ [unique asset payloads + alignment]   │
│ aliases share their owner's range    │
└──────────────────────────────────────┘
```

Payloads begin at byte `12 + 20 × asset_count`, directly after the manifest.
Assets are aligned to 4 bytes (NT_PACK_ASSET_ALIGN); the header and entry sizes
are multiples of 4, so the data start needs no padding. Entries are read through
the packed type: `resource_id` is only 4-byte aligned. The header stores no sizes:
the loader knows the byte length and the data start follows from `asset_count`.

A pack holds at most 2 GiB of asset data: offsets and sizes are 32-bit, and the
builder's data buffer grows by doubling.

Every entry stores its own file-relative `offset` and `size`, including aliases.
The builder adds the data start to payload-buffer offsets when writing
the manifest. `owner_entry` identifies shared runtime ownership; it is not needed
to find the payload bytes.

## Checksum

`checksum` is the low 32 bits of XXH64 (seed 0) over every byte after the
checksum field, from `NT_PACK_CHECKSUM_START` to the end of the file: `version`,
`asset_count`, the manifest and the payloads. The builder writes it; the runtime
verifies it on the first parse and on every reread of an evicted pack.

It detects accidental damage: a truncated or altered download, a damaged cache
entry, a file of the wrong length. It is not authentication. A complete pack
from another build passes it; matching packs to code is the deployment's job.

## Version policy

No backwards compatibility. Runtime asserts `version == NT_PACK_VERSION`. Old packs must be rebuilt when format changes. This is intentional: the engine is in active development, and maintaining backwards compat for a format that changes frequently adds complexity without benefit. Builder and runtime always agree on version.

`magic`, `checksum` and the checksum definition are the same in every version
from 5 on. The runtime verifies the checksum before it reads `version`, so an
intact pack of another version asserts on its version, and a damaged pack is
rejected before the parser asserts anything.

## Custom per-asset data

The manifest holds only what loading needs. A property every asset of a type has
belongs to that type's payload format. Game data about assets (tags, prices,
gameplay values) is the game's own BLOB: records keyed by `resource_id`, which is
the same hash in the builder and at runtime.

## Runtime parsing

Parsing requires a file mount; virtual packs accept registrations only. The
bytes are rejected in two cases, both with `NT_ERR_INVALID_ARG` before any
record is reserved or any byte retained:

- the bytes are not a pack: shorter than the header, or a wrong magic;
- the checksum does not match.

A rejected mount stays unparsed: `nt_resource_parse_pack` accepts corrected
bytes on it, while a resource-managed load ends in `NT_PACK_STATE_FAILED`.

Once the checksum matches, the pack is builder output and every violation
asserts: a `version` other than `NT_PACK_VERSION`, a manifest that does not fit
the file, an asset type outside
`NT_ASSET_MESH..NT_ASSET_LAST`, a byte range outside the payload region, a zero
resource ID or a malformed owner link. Every file type except FONT and ATLAS_PAGE
requires an activator configured before the first mount; a missing one asserts. Capacity
exhaustion asserts.

Each mount accepts one successful parse, including an empty pack. A later parse
returns `NT_ERR_INVALID_ARG` even after blob eviction: eviction preserves the
registered assets and original blob size. Resource-managed I/O restores
evicted bytes without parsing the manifest again. The URL/path must return
identical bytes for the mount's lifetime: reload asserts that the size and the
checksum match the first parse. The checksum covers the manifest, so the retained
records still describe the new bytes. Unmount and
mount again to replace the pack. A direct parse of an unparsed pack asserts while
resource-managed I/O loads it; a successful direct parse makes the bytes
caller-owned, so eviction and unmount never free them.

For direct parsing without resource-managed I/O, success retains the caller's
blob pointer without copying or taking ownership. The caller keeps the bytes
valid and unchanged until unmount or shutdown and frees them afterward. A rejected
parse does not retain the supplied buffer. Resource-managed I/O owns its loaded
buffer and frees it on eviction or unmount.

`owner_entry` rules:

- Entry i owns its runtime object when owner_entry equals i.
- An alias points to an earlier entry which points to itself. Chains, forward
  references and cycles are invalid.
- An alias has the owner's asset type, offset and size. Its resource ID
  remains independent.
- Equal byte ranges do not imply sharing: separately self-owned entries are
  valid. Ownership is explicitly authored by the builder, never reconstructed
  by sorting or searching ranges at runtime.

The registry has a preallocated stack of free uint16 indices, initialized to
return low indices first. Unmount and virtual unregister return each live index
once. A parse reserves N indices; its reserved stack suffix maps manifest ordinals
to registry indices while filling records:

```text
old_top = free_count
free_count -= N
r(i) = free_assets[old_top - 1 - i]
assets[r(i)].owner_asset = r(entries[i].owner_entry)
```

Parsing invokes no callbacks while using that suffix and retains no pointer into
it. Every live record stores its translated owner index before the suffix can be
overwritten by later frees. Empty packs access no stack entries. Registration
needs no temporary allocation or capacity-sized WASM stack array; the persistent
index stack uses two bytes per configured asset slot (4 KiB at the default limit).

## Asset data access

With the pack blob resident, a validated entry's payload begins at
`blob + entry.offset` and spans `entry.size` bytes. Runtime activators borrow
that range for the call. Payload ownership is defined in
[Owned asset data](resource.md#owned-asset-data).

## Debugging

Builder includes the `nt_builder_dump_pack(pack_path)` utility that prints pack contents to console. No external tool needed. It refuses a file whose checksum does not match: nothing else bounds the manifest.
