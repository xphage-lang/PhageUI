# PhageUI engine modules

## Realm folder structure

Folders mirror the realm path `AeonCoreX::PhageUI::<Module>`
(lowercase on disk, PascalCase in code):

```
src/aeoncorex/fusion/fusion.xp          index (no code)
src/aeoncorex/fusion/font/font.xp       AeonCoreX::PhageUI::Font
src/aeoncorex/fusion/core/core.xp       AeonCoreX::PhageUI::Core
src/aeoncorex/fusion/widgets/widgets.xp AeonCoreX::PhageUI::Widgets
src/aeoncorex/fusion/text/text.xp       AeonCoreX::PhageUI::Text
src/aeoncorex/fusion/layout/layout.xp   AeonCoreX::PhageUI::Layout
src/aeoncorex/fusion/input/input.xp     AeonCoreX::PhageUI::Input
src/aeoncorex/fusion/animation/animation.xp
src/aeoncorex/fusion/render/render.xp   AeonCoreX::PhageUI::Render
src/aeoncorex/fusion/resource/resource.xp AeonCoreX::PhageUI::Resource
src/aeoncorex/fusion/kit/kit.xp           AeonCoreX::PhageUI::Kit
src/aeoncorex/fusion/semantics/semantics.xp AeonCoreX::PhageUI::Semantics
src/aeoncorex/fusion/actions/actions.xp   AeonCoreX::PhageUI::Actions
src/aeoncorex/fusion/editor/editor.xp     AeonCoreX::PhageUI::Editor
src/aeoncorex/fusion/audit/audit.xp       AeonCoreX::PhageUI::Audit
src/aeoncorex/fusion/testing/testing.xp   AeonCoreX::PhageUI::Testing
```

Honest note: the folders mirror the realm, but the files do not
yet carry a file-scope `realm AeonCoreX::PhageUI::...`
declaration -- that would namespace every `fusion_*` pulse and
break the `.xui` lowering, the Android shell and every app
calling the flat API. The declaration lands when the compiler
gains a `use AeonCoreX::PhageUI::*`-style import for library
consumers; until then the folder tree is the structure contract.

The engine is plain XPhage split by responsibility. XPhage has no
include/import mechanism for a multi-file library yet, so every
build lists the engine files explicitly. **The list below is the
canonical one.** When a module is added, renamed, or removed,
update it here, in `tests/run_tests.sh`, in `tools/xui_compile.py`
(`ENGINE_FILES`, which stamps the build command into generated
`.xp` files), and in the example/README headers — together, in the
same change, never in one place only.

## Canonical build list

Entry file first, then the engine in this order:

```sh
$XPHAGE build <entry>.xp src/aeoncorex/fusion/fusion.xp src/aeoncorex/fusion/font/font.xp src/aeoncorex/fusion/core/core.xp \
    src/aeoncorex/fusion/widgets/widgets.xp src/aeoncorex/fusion/text/text.xp src/aeoncorex/fusion/layout/layout.xp src/aeoncorex/fusion/input/input.xp \
    src/aeoncorex/fusion/animation/animation.xp src/aeoncorex/fusion/render/render.xp src/aeoncorex/fusion/resource/resource.xp src/aeoncorex/fusion/kit/kit.xp src/aeoncorex/fusion/semantics/semantics.xp src/aeoncorex/fusion/actions/actions.xp src/aeoncorex/fusion/editor/editor.xp src/aeoncorex/fusion/audit/audit.xp src/aeoncorex/fusion/testing/testing.xp
```

Engine files only (what follows the entry):

```
src/aeoncorex/fusion/fusion.xp src/aeoncorex/fusion/font/font.xp src/aeoncorex/fusion/core/core.xp src/aeoncorex/fusion/widgets/widgets.xp src/aeoncorex/fusion/text/text.xp src/aeoncorex/fusion/layout/layout.xp src/aeoncorex/fusion/input/input.xp src/aeoncorex/fusion/animation/animation.xp src/aeoncorex/fusion/render/render.xp src/aeoncorex/fusion/resource/resource.xp src/aeoncorex/fusion/kit/kit.xp src/aeoncorex/fusion/semantics/semantics.xp src/aeoncorex/fusion/actions/actions.xp src/aeoncorex/fusion/editor/editor.xp src/aeoncorex/fusion/audit/audit.xp src/aeoncorex/fusion/testing/testing.xp
```

The order is dependency order for humans (font before core, which
builds the glyph table; render last, it paints everything). The
compiler resolves pulses across the files of one build, so the
order is a maintenance convention, not a linkage requirement — but
keep it anyway so every build command in the repo reads the same.
The entry file comes first by convention. The engine itself
uses only `extern "C"` xprt primitives and no `~link`, so it
builds unchanged on every backend/target.

## Modules

| File | Responsibility | Depends on |
| --- | --- | --- |
| `src/aeoncorex/fusion/fusion.xp` | Index only, no code: module map + build command. Kept in the build list so it cannot rot. | — |
| `src/aeoncorex/fusion/font/font.xp` | Generated SDF glyph atlas + proportional metrics: Inter Regular/Medium/SemiBold (UI) + DejaVu Sans Mono (code), 20×24 distance cells, per-glyph advance/bearing + GPOS kerning, ASCII 32–126 (`tools/gen_font.py`, sources+licences in `assets/fonts/`; do not edit by hand). `fusion_font_build`, `fusion_font_sdf`, `fusion_font_advance`, `fusion_font_kern`, `fusion_font_face`. | — |
| `src/aeoncorex/fusion/core/core.xp` | `PhageUI` forge (whole engine state), `FUSION_*` constants, packed colours, node arena + lifecycle (dispose/free-list/generation handles/keyed reconciliation/mount-dispose hooks), dirty invalidation + mutation batching + perf counters, theme/nav/overlay/state, the two `extern "C"` xprt primitives. | font |
| `src/aeoncorex/fusion/widgets/widgets.xp` | Builder API mirroring the `.xui` vocabulary: Orbit/OrbitH/Signal/Vision/Trigger/Spacer/Scroll, text field/toggle/slider/image + accessors, all `weave_*` modifiers, plus the professional set (checkbox/radio/progress/chip/avatar/badge/divider/search/app bar/tabs/lazy list/overlays/icon glyphs/async states/pickers/multi-asset images), `weave_key`/mount/dispose hook weaves; setters/weaves mark dirty via core `fusion_touch`. | core, input (caret re-clamp on programmatic text set) |
| `src/aeoncorex/fusion/text/text.xp` | Proportional text measurement (advance+kerning, face/weight/family), word-aware wrap, SDF glyph-run drawing (oracle + DL), node text paint (wrap/ellipsis/clip), cluster segmentation/bidi-lite, P0-3 shell-measured metrics cache + request queue, P0-4 spans/XPhage highlighter/editor line geometry. | core, font, render (`fusion_set_pixel` sink) |
| `src/aeoncorex/fusion/layout/layout.xp` | Deterministic integer flex/box layout, `fusion_measure` min/preferred/max constraint protocol (overlay sizing + weight-shrink floors consume it), clean-subtree measure/arrange cache skips + layout signature guard, scroll clamping + overscroll offset, split-panel pane sizing with min floors, overlay placement, RTL mirroring, safe-area insets, composed-Trigger container layout (a Trigger with children, e.g. virtual-list rows, arranges them; a childless Trigger stays a leaf button). | core, text, input (caret re-clamp after layout) |
| `src/aeoncorex/fusion/input/input.xp` | Hit-testing (inverse-mapped through the transform stack), hover/pressed/focus, touch-slop press/scroll gesture arbitration, scroll physics (fling/overscroll/nested handoff/scrollbar), multi-touch pointer table + pinch/two-finger recognisers with cancellation, split-divider drag, pointer + keyboard semantics per widget (hardware chords/shortcuts, editor caret/selection/handles, undo stack), action-id event queue, IME composition/sync, accessibility semantic tree + actions (live regions, adjustable, announce, focus order). | core, font, layout (scroll action) |
| `src/aeoncorex/fusion/animation/animation.xp` | `strand` tweens + springs (alpha/offset/scale/rotate, easings) on a deterministic injected clock. | core |
| `src/aeoncorex/fusion/resource/resource.xp` | Decoded-asset cache: LRU touch + byte-budget eviction (stable ids, pixel compaction, procedural fallback), hit/miss/eviction stats, surface/context-loss generation contract for shell texture rebuild. | core |
| `src/aeoncorex/fusion/kit/kit.xp` | Composed professional controls from existing node kinds (no new kind): card, accordion, select dropdown, tooltip (unanchored pill + anchored placement-flipping overlay), skeleton loading bars, spinner, segmented control, stepper, keyed virtual list (visible window + overscan materialised only; Scroll container + Trigger/Signal rows + spacers, list/listitem semantics). State on the composed nodes; absorb-event contract like every widget; explicit semantics role/state per control. | core, widgets, layout (tooltip placement) |
| `src/aeoncorex/fusion/semantics/semantics.xp` | Derived semantics tree: flat depth-annotated snapshot (role/label/value/expanded/selected/checked/disabled/focused/bounds) of the mounted scene, role/label queries, indented agent dump, snapshot diff keyed by (node, generation). Same role vocabulary as the TalkBack a11y tree; explicit `sem_role` wins over kind derivation. | core, input, kit (combobox value) |
| `src/aeoncorex/fusion/actions/actions.xp` | Named actions + keybindings: register/bind/rebind, scoped bubbling dispatch from the focused node (innermost scope wins, global fallback), dispatch by name, kit default bindings (segmented/stepper arrows, select Down/Enter, accordion Enter/Space) queueing the same events taps queue. | core, input, kit |
| `src/aeoncorex/fusion/editor/editor.xp` | Multi-line editor core (Capsid foundation): line buffer, 2D caret + selection anchor, insert/newline/backspace/delete over selections, word motion, smart home, undo/redo, dirty tracking, gutter width + visible-line window + caret geometry facts. Byte columns; grapheme/bidi/IME stay with the shell shaping layer. | core, layout (`fusion_min`) |
| `src/aeoncorex/fusion/audit/audit.xp` | Layout auditor: pure read over the mounted scene reporting parent/screen overflow, interactive sibling overlap, zero-size, undersized touch targets, text overflow, off-screen interactive, unlabelled controls and unlabelled explicit semantics roles, with a text report for humans/agents. | core, text, input, layout |
| `src/aeoncorex/fusion/testing/testing.xp` | Headless test harness: deterministic frame (layout + software render), find by key/text/kind, tap/key/type injection through the real input path, injected-clock tick, visibility/text/bounds assertions, audit gate, semantics finds, and the geometry-matrix harness (FusionMatrix: phone/tablet/desktop viewports, text scale, RTL, dark/light/high-contrast themes, audit + bounds + contrast gates per case). No window, no GPU, no wall clock. | core, widgets, layout, input, animation, render, audit |
| `src/aeoncorex/fusion/render/render.xp` | Software rasteriser + golden oracle: blending, SDF rounded rects/shadows, transform-aware paint, clip, widget/tree paint (rich-editor virtualised lines/gutter/spans/selection), display list v2 + DL-diff/text counters, damage rect + frame-signature idle skip (cached DL; oracle partial repaint with clean-subtree skip), PPM/PNG screenshots, PNG/JPEG/BMP decoding. | core, text, layout, input (slider geometry) |

Each module file header repeats its responsibility, dependencies,
and public API. "Public" means app/shell-facing; pulses marked
shared-internal are used across modules but are not app API.
XPhage does not enforce any of this — it is one compilation unit —
so the headers and this table are the contract reviewers check.

Known mutual references (honest, not hidden): `text` paints through
render's `fusion_set_pixel` while `render` calls text paint;
`widgets`/`layout` call input's `fusion_text_field_ensure_caret`.
If strict layering is ever needed, the framebuffer pixel sink and
the caret-scroll clamp are the two seams to move into core first.

## Adding a module

1. Create `src/aeoncorex/fusion/<name>/<name>.xp` with the standard header
   (responsibility / depends-on / public API).
2. Insert it into the canonical list above at its dependency
   position, and mirror the change in `tests/run_tests.sh`,
   `tools/xui_compile.py`, `src/aeoncorex/fusion/fusion.xp`, README, and example
   headers.
3. `tests/run_tests.sh` must still pass with the golden screenshot
   byte-identical unless the change deliberately alters pixels.
