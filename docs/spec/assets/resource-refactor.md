# Resource Refactor: What Is Left

The model of epic #501 is implemented: [Resource System](resource.md), [Async Loading](async-loading.md)
and [Pack Format](ntpack.md) describe it. This chapter lists the rest; #510 deletes it.

**Active, #510:** diagnostics that show a name's current asset separately from the assigned one, the
unused timing getters, `nt_resource_dump_pack`, and a browser proof of an SD to HD switch.

**Parked until a game needs it:**

- #508: retry of rejected bytes and waiting for a free I/O slot without spending an attempt.
- #509: recovery of programs and custom GPU owners.
- A direct atlas constructor, for an atlas that does not come from a pack.
- Resumable atlas activation, if the hitch of a large atlas becomes visible on a phone.

**Rejected:** priorities and automatic fallback, packs that own assets, assignments that wait for a
pack, counting of consumers, automatic dependency loading, KEEP or AUTO retention policies.

Out of scope of the epic: a new pack container, HTTP range streaming, worker decoding, scene
lifetimes, a mod stack.
