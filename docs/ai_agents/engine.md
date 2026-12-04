# Finding the engine code

The current application links the `odh_engine` library, defined in
[`engine/CMakeLists.txt`](../../engine/CMakeLists.txt). The shared engine lives in
`engine/odh-engine/` and uses platform adapters in `engine/platform/`. See the
[license notices](../../NOTICE.md) for the provenance of incorporated code.

## File map

| Where to look | Responsibility |
| --- | --- |
| `engine/odh-engine/src/app/` | Screen navigation, the open house, family creation and interface. |
| `engine/odh-engine/src/content/` | Finding installation resources, characters, families and expansions. |
| `engine/odh-engine/src/files/` | Reading archives, IFF resources and audio data. |
| `engine/odh-engine/src/simantics/` | Running object scripts, actions, autonomy, needs and lot rules. |
| `engine/odh-engine/src/world/` | Composing terrain, walls, objects and the lot view. |
| `engine/odh-engine/src/vitaboy/` | Character appearance, models and animations. |
| `engine/odh-engine/src/hit/` | Interpreting and playing audio events. |
| `engine/platform/` | Windowing, input, audio, files and startup for each system. |
| `engine/original-ui/` | Selecting previous readers and services used by the current presentation. |
| `engine/tests/` and `tests/` | Tests for the engine and reused services. Check the CMake target. |

## Following a player flow

`App::Frame`, in `app/App.h`, coordinates input, screens and application updates.
`LotSession`, in `app/LotSession.h`, maintains the house session. Simulation and
presentation have separate responsibilities: calling `LotSession::Update`
directly does not run a complete application frame.

For an interface fix, find its consumer in `app/` and the presentation service it
uses. For example, `app/ui/Desktop*` and `OriginalPCUI` connect the PC interface
to shared services. The source list in `engine/original-ui/CMakeLists.txt` shows
which files from `src/`, `include/odh/` and `tools/` participate in that path.

For saving, start with `app/front/LotSave`, the neighborhood model and the
`simantics/utils/VMTS1LotSaver` and `VMTS1InteractionCheckpoint` services. Check
both the house file and the character and neighborhood records. A successful
write does not prove that the save will restore correctly.

Career dialog substitutions use `content/TS1CareerDialog` to connect the active
VM parser to the shared `career_dialog_text` service. The current `Work.iff`
resources supply job offers, titles and descriptions, including the alternate
title bank and the selected language. Keep text encoding and fallback attached
to each returned fragment. The same service formats `TimeLocal` without changing
the simulation clock. Its tests cover selection rules; the engine consumer test
also exercises the actual parser and job provider. Neither establishes that an
entire dialog, including its illustration, matches the original on screen.

## Needs and action state

`VMAvatar` keeps current and previous needs as floating point values. Use
`GetMotiveDataFloat` for simulation and scoring. `GetMotiveData` provides the
original rounded integer value for script expressions and interface consumers.
Continuous changes form an ordered list: two changes to the same need can have
different rates and limits, so they must not be collapsed into a single entry.

Classic `ObjM` records store the precise values and changes. The native `ODHI`
record retains the execution graph, with compatible integer projections for
older readers. An optional `ODMP` record binds the precise state and decay phase
to those two records. Restore one validated source of needs; do not combine the
legacy projections and precise values. An older build can rewrite the records
without updating `ODMP`, so stale metadata must not overwrite its new progress.

`SIMI` also stores the full simulation counter. Restore that counter before
initializing classic need-decay timing; the displayed hour alone is not enough.
Native continuation metadata preserves the resident's existing decay phase.

The manager word at the end of an ordinary classic `ObjM` instance controls
whether its normal update may run and how long it must wait. Preserve that word
separately from its saved script frames. An inactive character can still exist
on the lot and be referenced by another script. Temporary checks and immediate
callbacks do not go through the normal-update gate.

Native continuation version 9 binds those manager words to a freshly saved
classic graph. Version 10 records that binding explicitly: normal saves bind the
words, while a direct execution snapshot can retain its previous unbound
semantics. Saving validates a bound graph; loading validates all participating
instances before publishing their execution state. Version 8 and earlier did
not maintain these words, so their stale classic tails must not disable native
characters when migrating. Builds that understand only an older continuation
format cannot reopen newer saves; use an updated engine on every device sharing
those saves.

Version 11 binds the synchronized `SIMI` balance and expense history to the
native snapshot. Version 12 makes that binding explicit and preserves the
ordered object-use records and current/last interaction context. Readers for
versions 2 through 11 remain supported. Older packages cannot read version 12;
use matching updated builds on every device sharing a development save.

Household accounting keeps a 32-bit balance and six records of eight expense
categories. Loading restores persisted balances and records; family activation
and travel synchronize balances without posting a transaction. Committed
transactions in categories 0–7 update the balance and current record once.
Checks and the original unlimited-funds mode do not post transactions.
Expense 8 updates the balance and reports a diagnostic without writing outside
the eight-category record. Saving synchronizes `SIMI` and the family's balance.
The day change follows the
original game's record-copy order, including its repeated older entries.
Do not replace that order with a conventional history rotation.

Object use is separate from the visible action queue. A Sim can acquire the
same object more than once at different script depths. Keep each ordered
target/depth/flag record and retire it when its child frame returns. Classic
saves count authored frames; native routing frames require an explicit depth
conversion. Loading restores counts already stored in the object; it must not
acquire those uses again. Object removal also reconciles pending action icons
and the current/last interaction context.

## Routing and occupied space

A Sim's requested space for a route and its currently applied space are
different values. Person Data 72 holds the live request; Person Data 73 supplies
the applied extension. The cached rectangle also matters: a script can clear
the applied extension while leaving that rectangle unchanged until the next
placement. The low bits of Person Data 68 and 84 can produce a zero-width
numeric rectangle, which is different from having no rectangle.

A TS1 route retains the request captured when it starts. Nested entry-point
scripts can temporarily clear the live request without erasing the route's own
value. Apply it at successful arrival, after the final turn or chair action,
using the existing placement checks. Do not bypass collision rules because a
Sim is seated or infer a missing request from a live field that a child script
has already cleared. These rules are separate from the TSO routing path.

Continuation version 10 preserves the route-owned request and the exact cached
rectangle. Bound saves cross-check the rectangle against the classic `ObjM`
record. Older native snapshots do not contain the route-owned request; loading
them must not invent one. Original classic saves retain their saved rectangle.

Validate saved routes before running load callbacks. At that point, the loader
has object poses but has not registered the room's door connections yet. Its
explicit candidate check uses the same pure connection rule as registration,
without publishing positions or running scripts. Final restoration still
requires the actual registered connection. Direct snapshot validation does not
silently fall back to the candidate check when a connection is missing.

Script room numbers are signed. An object outside the world reports `-5` to
game scripts; a real outdoor room can report `0`. Keep this distinction separate
from the spatial cache, which uses room index `0` for off-world membership.
Publish the script value after positioning and after restoring old native
object-data banks. Saving must retain it even when an unchanged template has
the former native value `0`. For example, the original billing script skips
negative rooms; treating an absent Sim as an outdoor object adds it to the bill.

A decoded off-world position also belongs to a saved non-family visitor.
Family activation preserves that participant for checkpoint restoration; the
legacy visitor cleanup applies only without decoded saved positions. Explicit
former-resident reconciliation still follows neighbourhood ownership.

Room satisfaction has a separate cached logical map in
`TS1EnvironmentGeometry` and `VMContext`. Query it by the Sim's position;
rendering and routing room numbers are not interchangeable with this map.
The original calculation counts repeated visits to tiles, floor and wall
coverage, eligible objects, daylight and artificial light. Reusing unique
rendered floor area gives different results.

For example, removing floor covering must update the logical coverage and
rebuild the room geometry when the edit is committed. Object scripts use the
existing Refresh operations to update contributions. Keep the original wall
type separate from a dynamically allocated drawing resource number. These
caches are reconstructed from game data and edits, without adding save fields.

## Autonomous choices

`VMFindBestAction` evaluates autonomous interactions; `VMFind5WorstMotives`
supplies the ranked needs used by scripts. Both consume precise needs. Their
comparisons and sorting order are preserved in `VMTS1AutonomyPolicy`.
For example, two nearly equal needs can exchange places under the original
sort. Replacing it with a stable sort changes the values returned to scripts.

Keep interaction checks in their original order: checks can consume random
values and alter an interaction's advertised effects. Species and household
role are separate fields; a family pet does not become human because its role
is zero. Likewise, an object burning and an object being in use are different
flags. Authored checks decide whether an in-use object admits an interaction.

Selection and execution are separate. `Find Best Action` stores the selected
interaction in ObjectData `TreeTableEntry` and its target in the stack frame.
`Gosub Found Action` executes that selection and returns the action's result.
It does not take the next player command or repeat the interaction's test.
`Idle For Input` checks the first pending command before handing control to it.

Each frame also has a `PrimitiveState`. An idle instruction that resumes after
a nested action is different from a newly entered idle instruction. This state
must not be inferred from `ActionTree`, which describes general action
membership. The classic `ObjM` stack record already has a field for it.

Cancelling a pending command removes it and notifies its target. Cancelling the
active command leaves the action available for authored cleanup. When necessary,
the original person scripts supply an internal cancellation action; it must not
appear as an extra player command. Keep UI indices and UIDs connected to the
actual queue even when internal or suspended actions are hidden.

The native queue still adapts original records to nested engine frames. Queue
changes need checks of player input, action handover, saving and continuation,
including actions that are already running. Matching the chooser or passing an
isolated queue test does not establish original interruption timing in every
situation.

## Handheld rendering and file access

| When playing | What the engine reuses |
| --- | --- |
| The camera moves across a lot | The renderer keeps three layers of scenery and a 64-pixel margin. It draws newly exposed strips when possible. |
| A Sim moves in front of furniture | Cached scenery supplies both color and depth. Depth determines which part of the Sim the furniture hides. |
| A player enters a house | The engine uses archive indexes to find the residents' outfits and reads the portraits needed for the household panel. |
| An action menu opens on a handheld or Android | The engine draws the selected Sim's head from the avatar in memory and caches the image while the angle stays the same. New 3DS draws a smaller image for its touch menu. |
| The HUD or action queue draws a Sim or pet | Both prefer the face cell from BMP 2002. Without that resource, portable builds render and cache the loaded head. The PC uses its existing portrait renderer. BMP 2004 is a fallback. |
| Part of the screen changes on Vita or Switch | The host can upload just the changed bands of pixels. Scrolling or a transition can trigger a full upload. The debug log records the bytes sent for the canvas. |

The New 3DS draws the lot at 400×240. Its lower screen can reuse that image on
alternate frames. Vita draws the world at 400×300 at near and medium zoom and
uses an 800×600 interface. Far zoom uses the full 800×600 world. Switch and
Android default to a shared 800×600 canvas. Keep touch, object placement,
selection and the selected Sim marker aligned with the world projection when
changing the resolution.

Vita and Switch keep low graphics defaults. Their graphics menu saves explicit
choices for source-backed terrain detail, lighting, character detail, shadows
and interface effects. New 3DS applies shadows, lighting, terrain and character
detail to the active lot through its compact settings menu.

## Separating the product from previous tools

The `src/`, `include/odh/`, `native/` and `tools/` directories also contain
components from a previous implementation and inspection programs. Some readers
and presentation services were incorporated into the product; others are
optional with `ODH_BUILD_LEGACY_TOOLS`. A file existing, or a test passing in
that area, does not mean the current application uses that behavior.

Before changing a service, check its CMake target, its callers and the path to
the player's screen or action. Preserve integrated components rather than
creating a second simulation to solve an interface problem.

## Constraints to preserve

- PC uses a single screen. The New 3DS adapter has its own presentation and input.
- Shared rules belong in the engine; system windows, devices and paths belong
  in the platform adapters.
- Game scripts and resources define object behavior. Avoid exceptions based on
  the name of a piece of furniture to hide a general problem.
- Commercial data, saves and cache are separate. Changes to importing or saving
  must preserve source files and explain incompatibilities.
- Internal contracts and classes may change. This section is not a public
  plugin API or a guide to creating new expansions.

Origins and legal notices are in the [engine README](../../engine/README.md#origin-and-licenses)
and [NOTICE.md](../../NOTICE.md).
