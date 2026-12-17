# Runtime ABI contract

The declarations in `include/vmod/abi` define the C ABI. Export the undecorated
`vmod_start` entry point; `vmod_stop` is optional. No exception may cross the ABI.
Keep the existing structure layouts, field order and calling convention when
building a compatible extension.

## Ownership and lifetime

All API calls and callbacks run on the runtime owner thread. Input strings are
borrowed for the duration of a call. Output strings are copied into caller-owned
buffers. Tokens belong to the creating mod context and expire when it stops.
Scene output structures are caller-owned; request tokens and scene control also
belong to the creating mod.

Before using an optional extension, check its capability, the API table size
and its function pointer. The C++ SDK provides `vmod::supports` for table and
capability checks. Never infer availability from an SDK version alone.

SDK 0.1.32 adds `VMOD_CAP_SIMULATED_SCENE` at bit 49. The appended
`get_simulation_entity` and `set_simulation_scene` entries have x86 offsets
240/244 and x64 offsets 464/472. Existing ABI 1 offsets remain unchanged.
Entity queries return the bounded native model layout and its initial pose.
Human entities carry their authored profile name; primitive names may be empty.
IDs are local to the supplied scene generation and never expose game addresses.

A simulated scene supplies complete named current/previous node coordinates for
every discovered model, model visibility, animation metadata, elapsed ticks and
the camera. All arrays are borrowed for the call. A successful submission holds
native world simulation while the ordinary scene rendering and menus continue.
It writes physical node history; the older local-pose API remains a temporary
render override. Missing native model nodes are rejected. Camera zoom targets
retain the native layer easing. The adapter recaptures scene telemetry after
applying a submitted frame.

The consumer's scene-control flags determine restart locking; simulated
presentation adds a hold without imposing a restart lock. With restart unlocked,
scene telemetry distinguishes the visible native pause menu from the internal
simulation hold. The local-pose API also accepts cosmetic overrides while a
simulated scene is held. It validates scene, capture sequence, mesh revision,
complete node ownership and all coordinates before applying any changes. It
translates each node's previous position by the same correction, and the next
simulated frame replaces the override.

Simulated presentation shares the scene-control owner. A null submission releases
it and restores the captured native node history, visibility, camera, scale and
timer. Owner stop also releases it; failed restoration retains ownership for a
later cleanup retry. Scene changes invalidate the old entity layout. This
experimental presentation contract does not implement gameplay, networking or
level effects for its consumer.

SDK 0.1.33 adds `VMOD_CAP_SIMULATED_RUNNERS` at bit 50 and appends
`get_simulation_runner` at x86 byte 248 and x64 byte 480. API table sizes are
256 and 488. Runner descriptions expose a generation, stable scene-local ID,
kind and authored position. Addresses and native class tables remain private.
The extended scene adds complete runner poses and confirmed result metadata;
its sizes are 224 and 240.
The historical scene sizes 200 and 208 remain accepted through
`VMOD_SIMULATION_SCENE_V1_SIZE` without reading the extension.

Runner poses project position, image color and image/item visibility. Model
runners retain the named-node projection. Confirmed item flags invoke native
reward registration only if that item is absent from the local actor's native
collection list; repeat frames and presentation rebindings do not repeat awards.
Only canonical authoritative collections should carry that flag. Such confirmed
gameplay rewards persist until the game's ordinary scene restart; null scene
submission restores visual state, not the confirmed collection history.
Runner poses alone do not dispatch animation/particle execution or scripted messages.

SDK 0.1.35 adds `VMOD_CAP_SIMULATED_MODEL_RUNNERS` (bit 53). The appended
`get_simulation_model_runner` entry at x86 byte 252 and x64 byte 488 maps a
scene-local model entity ID to its owned level-runner ID. Humans and absent
associations return `VMOD_NOT_FOUND`. Generation, owner-thread and scene ownership
rules still apply. The model's current animated pose does not establish its
identity. API table sizes are 256 and 496; earlier field offsets and all existing
scene/entity/runner structure layouts are unchanged. The x86 entry occupies
previous trailing alignment padding. Check capability, table extent and pointer
before calling it.

SDK 0.1.36 adds `VMOD_CAP_SIMULATED_ACTOR_STATE` (bit 54) through the existing
scene submission entry. The scene appends `actor_state_present` and a value
`vmod_simulation_actor` containing contact flags, the input window, direction and
motion frame/step/divisions. Scene sizes become 264 bytes on x86 and 288 on x64.
All previous field offsets, API table layouts and `vmod_scene_actor` layouts
remain unchanged. The earlier effects prefix remains accepted through
`VMOD_SIMULATION_SCENE_EFFECTS_SIZE` (232/256 bytes); older prefixes never read
the actor tail.

A present actor state requires this capability. Flags must use the existing
contact mask, the input window must be 0 or 1, direction must be -1 or 1, and the
motion step cannot exceed its divisions. While the submitted scene is current,
`get_scene_actor` reports those fields and clears stale native contact samples.
Personal body/layers, camera and native bot-disable support remain native values.
Null submission, owner release, a scene change or a legacy frame restores the
native actor-state view. This keeps older input/companion consumers consistent
with the externally simulated animation without moving gameplay logic into
Platform.

SDK 0.1.37 adds `VMOD_CAP_SIMULATED_MODEL_POINTS` (bit 55) and appends
`get_simulation_model` at x86 byte 256 and x64 byte 496. API table sizes become
264 and 504 bytes. The new metadata and named-point structures are 88 and 80
bytes. Existing API offsets and scene, entity, frame and mesh layouts remain
unchanged. `VMOD_SCENE_POINTS` remains 128; `VMOD_SIMULATION_POINTS` is 512.

A zero-capacity query returns model metadata without writing points. Otherwise
the caller supplies a point buffer and its capacity. Insufficient capacity returns
`VMOD_LIMIT` with metadata and leaves the point buffer untouched. Successful
queries copy every named point and its original position. Generation, thread and
scene ownership checks still apply. The legacy entity getter returns `VMOD_LIMIT`
for models exceeding 128 points without modifying its output structure.

With this capability the existing scene submission accepts complete model poses
up to 512 points. Larger poses are invalid; hosts without the capability reject
poses over 128 with `VMOD_NOT_SUPPORTED`. Local actor capture, remote meshes and
cosmetic local poses retain their previous 128-point contract.

SDK 0.1.34 adds `VMOD_CAP_SIMULATED_EFFECTS` (bit 52) through the existing scene
entry. Its scene sizes are 232 and 256; the 0.1.33 prefix sizes remain accepted
through `VMOD_SIMULATION_SCENE_RUNNERS_SIZE`. Earlier ABI 1 offsets and API table
sizes are unchanged. The effect list contains unique nonzero event sequences,
runner IDs and gameplay ages. A nonzero runner starts its original native
animation/particle routine once per event and advances it with a bounded catch-up
budget. A zero runner carries a sound filename; sound events must be ordered by
sequence. Repeat submissions do not repeat sound, muted and more than 15-tick-old
sounds are consumed without playback. Particle impulses use the current owned
local pivot. Effect simulation stays cosmetic and never supplies actor physics
or outcomes. Null scene submission resets owned effects along with the runner
projection. Scripted message text and presentation remain consumer-owned.
With `VMOD_CAP_HUNTER_EFFECTS` also present, this capability permits multiple
distinct NPC charge actors within the existing effect-list limit. Hosts without
it retain the historical one-charge validation.

Confirmed trick flags run the stock trick glyph, sound, HUD and collection path
once, preserving the previous native active-area pointer around the call. Predicted
visibility alone never grants an item or trick. Under `VMOD_CAP_SIMULATED_RESULT`
(bit 51), `VMOD_ACTOR_SIMULATION_RESULT` presents the stock Free Roam win/death
screen using the submitted confirmed state and gameplay ticks. The scene must
be held, restart must remain unlocked, and the confirmed outcome delay must be
zero. An open pause menu or resume countdown returns `VMOD_LIMIT`; retry after
resume. Repeated presentation of the same result is idempotent. Competitive
results remain owned by the Multiplayer round. Gameplay ticks exclude pause
time, while network simulation ticks continue to order pause/resume inputs.
An unlocked native restart first releases the old external presentation, then
advances the native scene generation even when the engine reuses scene addresses.
An unlocked hold forces the native pause bit only during the physics update;
outside that call the bit retains its real menu/countdown meaning. Releasing the
hold preserves an open native pause menu.

`set_player_model` copies a recipe for a safe render frame. A null recipe restores
the original and releases ownership. Model `layers` are effective clothing
layers; the host adds only the shared skeleton. `get_game_profile` returns
`VMOD_NOT_FOUND` until a valid profile is active. Its `installation` is the
lowercase SHA-256 of the canonical game image path. Its `file_id` is the exact
decimal save identifier, including leading zeroes.

`get_game_window` exposes a native window handle for embedded controls. It becomes
invalid after shutdown. `get_menu_language` copies the game's zero-terminated
Localizator language code.

## Input

`vmod_input_request.keyboard` contains one bit per Win32 virtual key.
`controllers` selects XInput slots 0 through 3 by bit. Snapshot controller masks
contain XInput buttons and the additional trigger bits LT `0x10000` and RT
`0x20000`. `focus_generation` increments on focus loss, including changes between
frame callbacks. Consumers use a new generation to discard stale held input.

## Menus

Legacy menu control `x` and `y` values are centers in the top-left-normalized
game content area. Action zero belongs to the platform's Back control and
dismissal. Styled controls use screen fractions for centers and widths; height
and font size use 1360 by 768 reference units. A zero tint selects the default;
other tints use `0xRRGGBBAA`.

The high 16 bits of `vmod_styled_menu_page.flags` optionally identify the page.
Keep this ID stable during content updates. A different ID triggers a fade even
when the title is unchanged. Modal page submissions are copied for the current
game menu; a null page dismisses the owner's page. See [menu layout](menu-layout.md)
for layout and navigation conventions.

## Scene drawing

Scene drawing copies borrowed data. A null scene releases the draw slot.
Styled label entries correspond one-to-one with the scene labels and are copied
before return. Null styles select the original label behavior. A null camera
target restores the scene camera and local actor visibility.

Label positions use game design units with the origin at the bottom left.
Label text is UTF-8 and NUL terminated. Style anchors are fractions from zero to
one measured from the bottom-left of the text bounds. A zero `max_width`
disables width fitting. `raster_size` accepts 32, 64 or 128. `extended_text` is an
optional NUL-terminated UTF-8 override for longer labels.

Scene mesh points use world coordinates with positive Y downward. Remote actor
points are world-space XYZ coordinates ordered by their names. Remote actor
`rgb` stores red in the least significant byte; body and effective clothing
layers use the `VMOD_MODEL_*` identifiers. Drawing remote actors creates
independent native actor graphs and borrows names and points only during the call.

An externally simulated local pose uses the current scene mesh's point order.
That order follows render primitives and can differ from the simulation model's
native node order. The host checks the same complete set of owned node addresses
without requiring their ordering to match; foreign or repeated nodes are rejected.

Under `VMOD_CAP_INFECTED_MODEL_PREPARE` (bit 48), call `scene_actor_action` with
`VMOD_ACTOR_PREPARE_INFECTED_MODELS` and the current scene generation while the
round is held. `VMOD_LIMIT` means preparation is incomplete; call again on a later
frame. `VMOD_NOT_FOUND` means the scene or local actor is not ready. `VMOD_OK`
confirms a detached local infected outfit and enough native infected remote
models for the supported remote capacity. Preparation does not change the local
outfit or show the detached models. It is scoped to the current native scene and
actor; scene transitions and presentation release discard remote preparations.
Hosts without this optional capability keep the original outfit actions.

The local aim blend is a scene-owned draw-only value from zero to one; zero
restores the local model. Hunter presentation positions use scene coordinates.
A zero generation with an empty list releases the presentation slot.

`set_hunter_indicator_hidden` is available under `VMOD_CAP_HUNTER_INDICATOR`.
Pass one to hide Vector's stock off-screen pursuer sprite across track loads.
Pass zero to release the request and let the game render the sprite normally.
Only one mod owns this setting at a time. Runtime also releases it when the
owning mod stops. The game continues to update the pursuit and indicator state.

## Store and population

Population counts contain Downtown, Construction and Techpark, in that order.
Each location has eleven Story levels followed by nine Bonus levels, in ascending
order starting at 01. Submitting counts copies all sixty entries to stock
location and level cards. A null population clears the owning mod's badges.

Store price overrides temporarily make native catalogue entries free. Passing
zero restores the prices.

## Temporary trick access

SDK 0.1.31 appends `set_trick_access(void*, uint32_t enabled)` under
`VMOD_CAP_TRICK_ACCESS` (bit 47). Earlier ABI 1 offsets remain unchanged.
The entry is at byte 236 on x86 and 456 on x64; table sizes are 240 and 464.
Check capability, table size and pointer before use.

One mod owns the temporary request. Only 0 and 1 are accepted; a second owner
receives `VMOD_DUPLICATE`. Stop restores normal availability, retaining ownership
and retrying if restoration fails. Enable before loading a multiplayer map and
release when the gameplay activity ends. This overrides trick purchase and lock
queries without buying items or writing progression. Other shop groups and native
movement timing, obstacle conditions and action selection remain unchanged.

### Authoritative trick presentation (SDK 0.1.38)

`VMOD_SIMULATION_TRICK_ACTIVE` in a runner pose projects the controlled actor's
authored trick-area entry/exit through the native presentation callbacks. It
applies only to trick areas and requires a live local actor. It does not award
points or change collision geometry. `VMOD_SIMULATION_TRICK_CONFIRMED` remains
the separate, idempotent native award and original completion animation. Item
confirmation starts the original pickup animation before recording its reward.

### Predicted item effects (SDK 0.1.39)

`VMOD_CAP_PREDICTED_ITEM_EFFECTS` (bit 56) enables
`VMOD_SIMULATION_ITEM_PREDICTED` on item runner poses. This starts the original
native pickup animation immediately without registering a reward. While either
the predicted or confirmed collection flag remains set, native actions own the
sprite visibility and animation; repeated scene submissions do not hide,
restart or reposition that animation. Confirmation registers the reward once
without replaying the animation. Clearing an unconfirmed prediction resets the
native item before applying its restored visibility. Ordinary scene release
restores the original item presentation. Structure and API table sizes remain
unchanged. Consumers must check the new capability before submitting the flag.

### Input labels and Windows text (SDK 0.1.40)

The C++ headers add `vmod::valid_binding` and `vmod::controller_name` in
`vmod/controller_buttons.hpp`. The Windows helper `vmod::binding_label` in
`vmod/binding_label.hpp` formats the keyboard or controller input using the
caller's translator. Include Windows headers with `NOMINMAX` defined.
`vmod/windows_text.hpp` provides checked UTF-8 and UTF-16 conversions.
An empty string is valid. Invalid input returns an empty optional.
These build-time helpers leave the C ABI, capabilities and saved bindings
unchanged.