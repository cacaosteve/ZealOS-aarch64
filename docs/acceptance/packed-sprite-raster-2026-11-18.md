# Packed sprite raster comparison — 2026-11-18

The ARM64 `Sprite3` entry point now reads the packed record layout described by the pinned `System/Gr/Gr.HH` and `SpriteNew.ZC`. `Sprite3Aligned` retains the previous ARM64 bridge layout for existing callers that explicitly construct those records. The existing bounds and rendering restrictions of the raster bridge still apply.

On stock x86 ZealOS V2.03.120, booted in a disposable QEMU q35 VM from `stock-x86-reference.iso` (SHA-256 `e1c1cde8db3c25f112d864276b41f2d2ad63c3e87796311ca9e319d3e75fb7b7`), the following commands produced pixel value `5` and restored color `3`:

```c
U8 s[21]={1,5,7,2,0,0,0,1,0,0,0,8,4,0,0,0,6,0,0,0,0};
CDC *d=DCNew(32,32); d->color=3; Sprite3(d,0,0,0,s); d->body[230];
d->color;
```

The same color, shift and point stream is checked on ARM64 by `StockPackedTest` in `tests/compat/StockPackedReference.ZC`. The record-by-record ARM64 checks compare packed streams with the legacy aligned renderer and verify that the following record is reached. These checks cover element types 2–29; they are not a pixel-by-pixel comparison of every shape against stock x86.

Validation:

- `make check-sprite-packed` passed.
- `python3 scripts/check-compat.py --pci --probe-module /System/Win.ZC` passed, including the existing graphics and sprite checks.

## Expanded stock comparison

The review ran `tests/compat/StockPackedRasterCompare.ZC` on both systems.
For the stock run, a disposable copy of the ISO above had only the data extent
of `/Home/SSE.ZC` replaced with this fixture, padded to the original file size;
the original ISO was not modified. The original ZealOS system was booted with
QEMU q35 and the fixture was included from its command line. Both systems
rendered every sample and returned 42. Counts and weighted pixel sums are a
useful comparison, but matching sums do not prove identical pixels.

| Packed record | Stock count / sum | ARM64 count / sum |
| --- | ---: | ---: |
| Line | 22 / 138292 | 21 / 134505 |
| Rectangle | 273 / 1748565 | 240 / 1482600 |
| Circle | 59 / 630700 | 57 / 621019 |
| Text `AB` | 43 / 213913 | 43 / 213913 |
| Open quadratic B-spline | 35 / 261016 | 36 / 270165 |
| Open cubic B-spline | 38 / 265244 | 42 / 299404 |
| Mesh | 100 / 668626 | 231 / 1543157 |
| Shiftable mesh | 75 / 731234 | 231 / 1756601 |

At the time of this comparison, the line, rectangle, circle and spline samples
differed from stock; this comparison alone did not establish rendering parity. The rectangle
difference is consistent with stock filling both ends of its polygon, whereas
the ARM64 axis-aligned rectangle uses width and height as pixel counts. Stock
mesh lighting is probabilistically dithered: a second stock run produced a
different mesh count, so the mesh sums are not deterministic parity checks.
The stock meshes and both ARM64 meshes did render nonzero pixels.

The review also found that stock honors `Sprite3`'s optional `just_one_elem`
argument and applies transformed shiftable-mesh offsets as CDC translation. The
ARM64 bridge now supports both, with guest regression checks. At that point the
spline rasterizer discarded nonzero control-point Z values; the comparisons here
use zero-Z points. The follow-up below addresses that specific issue, while
full 3D spline parity remains open.

## Raster follow-up — 2026-11-18

The previously recorded line, rectangle, circle and spline differences above
were reproduced as strict guest checks before changing the raster paths. Stock's
32.32 line stepping, inclusive nondegenerate rectangle fill, fixed-point angular
circle recurrence, and adaptive Bezier sampling are now used for the covered
cases. The original stock fixture was rerun on a disposable stock x86 VM, and
`StockPackedGeometryChecks` checks count, weighted sum, and a position-sensitive
hash over all 4096 pixels against the new stock results. It covers one line,
rectangle, circle, text sample, and open quadratic and cubic splines. The hash
is not a proof of pixel-for-pixel identity, but is stronger than the earlier
count and weighted sum alone.

A second stock fixture, `StockPackedGeometryExtraChecks`, verifies the same
three measurements for reversed and negative-slope lines, a point-sized line,
a reversed rectangle, a zero-width rectangle, radius-one and radius-two
circles, closed quadratic and cubic splines, partially clipped lines in both
directions, and a negative-radius circle followed by a point. The rectangle and circle
expectations are derived from the running stock system, including the radius-one
circle's center pixel and stock's empty zero-width rectangle.

A separate ARM64 regression verifies spline control-point Z under an affine
transform. Spline control points now retain Z through control construction and
projective interpolation, but the existing projective clipping and depth-buffer
paths have not been compared exhaustively against stock. Thick-line fallback,
transformed circles, depth-buffer drawing, the bridge's on-top screen-coordinate
convention, other clipping cases, and mesh lighting also remain outside these
sample-based parity claims.

The PCI 3D application probe completed successfully after the raster changes.
Its guest checks covered mesh and interpolation fixtures, GrModels Man and
Ball sprite generation, KeepAway rendering and input, and Titanium rendering,
input, Escape, and terminal recovery. The `/System/Win.ZC` module probe,
packed-sprite guest checks, and ARM64 source checks also passed. These are
functional regression checks; they do not extend the stock pixel comparisons
to the cases listed above.

## Additional stock comparison — 2026-11-18

`tests/compat/StockPackedAdvancedCompare.ZC` was run on the stock x86
V2.03.120 ISO in a disposable QEMU q35 guest and on the ARM64 PCI guest.
Both executions returned 42. The test prints nonzero-pixel count, weighted
pixel sum, and a position-sensitive hash for each 64×64 image; matching
measurements are strong evidence for these samples, not exhaustive parity.
The stock image was a disposable copy with only `/Home/SSE.ZC`'s data extent
replaced by the fixture; the original ISO was not changed.

| Case | Stock | ARM64 | Observation |
| --- | ---: | ---: | --- |
| Line, thickness 3 | 69 pixels | 63 pixels | Different bitmap |
| Line, thickness 5 | 125 pixels | 105 pixels | Different bitmap |
| Farther point drawn over nearer point | color 3 | color 7 | ARM64 fails this occlusion case |
| Nearer point drawn over farther point | color 7 | color 7 | Same bitmap hash |
| Horizontally scaled line | 42 pixels | 42 pixels | Same bitmap hash |
| Horizontally scaled rectangle | 533 pixels | 533 pixels | Same bitmap hash |
| Horizontally scaled circle | 69 pixels | 33 pixels | Different bitmap |
| Partially clipped rectangle | 169 pixels | 169 pixels | Same bitmap hash |
| Partially clipped circle | 6 pixels | 6 pixels | Same bitmap hash |
| Triangle mesh, three consecutive draws | 95, 124, 146 pixels | 231 pixels each | Different; stock output varies |

The three stock mesh counts are from one invocation; another invocation gave
different counts, consistent with its dithered lighting. These samples do not
establish identical lighting, shape edges, transforms, clipping, or depth
behavior in general. At that time the comparison fixture reported results
without asserting that the different cases matched.

## Raster fixes — 2026-11-18

The point path now preserves the transformed Z coordinate for depth-buffer
plotting. Bounded, unbrushed thick sprite lines use stock-style fixed-point
steps, perpendicular spans, and round caps. Axis-aligned affine-transformed
circles use the stock transformed-ellipse sampling approach. The advanced fixture now
asserts stock counts, weighted sums, and hashes for both tested line widths,
both point depth orders, and the horizontally scaled circle with ordinary and
XOR colors. The XOR result was also measured on the stock x86 guest. A separate
guest check covers XOR drawing through the point depth buffer. The stock circle
count above corrects a transcription error in the original comparison.

At that stage the checks covered particular shapes and a horizontal scale.
The depth-line and affine-circle follow-ups below expand that coverage. Mesh
lighting remains a separate known difference.

## Depth-tested lines and rotated/sheared circles — 2026-11-18

`StockDepthLineCircleCompare.ZC` was run on the disposable stock x86 guest
and ARM64. For bounded, unbrushed packed thick lines with affine transforms,
the ARM64 raster now carries endpoint Z through the round caps and each span,
and interpolates Z along the line. Stock-derived bitmap checks cover a farther
line, a nearer line, occluded XOR, a transformed Z value, and two lines whose
depth order changes along the segment. Separate ARM64 regressions cover a
point-sized line, mirrored line occlusion, and an on-top screen context. Each stock-derived check uses
pixel count, weighted sum, and a position-sensitive hash.

The same fixture compared circles of radius 10:

| Transform and color | Stock count / sum / hash | ARM64 count / sum / hash |
| --- | --- | --- |
| 90° rotation, ordinary | 59 / 635859 / 175372637 | 56 / 611912 / 2067512608 |
| 90° rotation, XOR | 59 / 635859 / 175372637 | 48 / 524496 / 2100021975 |
| Horizontal shear, ordinary | 59 / 644140 / 453738516 | 56 / 616532 / 1766744027 |
| Horizontal shear, XOR | 58 / 633514 / 1394012149 | 48 / 528458 / 1158392708 |

The follow-up below fixes the covered rotated and sheared examples. The stock
rotation counts and sums above correct a transcription error in the original
record. Depth-tested lines with brushes, projective transforms, widths of 64 or
more, coordinates or depth steps outside the bounded path, or purely Z-axis
segments retain the previous fallback and are not covered by this fix.

## Affine circle follow-up — 2026-11-18

The default affine matrix path now uses the stock-style transformed ellipse
sampler for rotation and shear as well as axis-aligned scaling. The original
four rotation/shear cases above now match the stock counts, weighted sums,
and position-sensitive bitmap hashes, including XOR. A second fixture compares
diagonal rotation, vertical shear, XOR rotation, reflection, combined shear,
and a small rotated circle; all six matched a disposable stock x86 guest.

The small rotated-circle comparison also confirmed that stock does not draw
the previously assumed cardinal-edge pixel. The combined transform regression
now checks the stock-matching pixel and uses an off-screen CDC for its geometry
phase, avoiding interference from live window composition. A separate
rotated-circle check exercises an on-top screen CDC. These samples do
not establish parity for projective transforms, custom callbacks, all thick
brushes, depth-buffer cases, or every possible affine matrix.

## Projective, callback, brush, and depth circle comparison — 2026-11-18

`StockCircleModesCompare.ZC` ran on the disposable stock x86 V2.03.120 guest
and the ARM64 PCI guest. Each case uses the same 64×64 CDC and packed circle
record, reporting pixel count, weighted sum, bitmap hash, callback calls, and
where relevant a sampled color and depth. Equal hashes are evidence for these
particular samples, not proof of parity in all cases.

| Case | Stock | ARM64 | Result |
| --- | --- | --- | --- |
| Thin untransformed circle | 59 pixels; hash 1423538987 | 59; same hash | Match |
| Fourth matrix row set | 59; hash 1423538987 | 53; hash 554836406 | Different semantics |
| Custom translation callback | 59; hash 580655583; 4 calls | 56; hash 2029019763; 65 calls | Different |
| Custom shear callback | 59; hash 1072146151; 4 calls | 56; hash 1268748146; 65 calls | Different |
| Thickness 3 | 220; hash 790408081 | 59; hash 1423538987 | Different |
| Thickness 5 | 378; hash 1492702546 | 59; hash 1423538987 | Different |
| Near thin circle, then farther | 59; hash 2144005028 | 59; same hash | Match; sample color 3, depth 10 |
| Farther thin circle, then nearer | 59; hash 1423538987 | 59; same hash | Match; sample color 7, depth 0 |
| Thickness 3 with depth, nearer first | 220; hash 1565879833 | 59; hash 2144005028 | Different bitmap; both samples color 3, depth 10 |
| Translated callback with depth, nearer first | 59; hash 862419149; 8 calls | 56; hash 2096713411; 130 calls | Different bitmap; both samples color 3, depth 12 |

The matrix-row test is not a comparison against stock projective rendering:
stock `Mat4x4MulXYZ` uses only the first three rows, while the ARM64 bridge
interprets a non-affine fourth row using homogeneous division. It documents a
behavioral divergence rather than showing which projective image is correct.
The callback cases also differ in invocation count, which matters for callbacks
with side effects. The selected 3×3 custom brush produced 59 pixels on ARM64;
stock produced 129 in one fixture build and 220 in a second, so this particular
brush result needs further investigation before treating either stock output as
a stable reference. The other comparisons above do not establish behavior for
all brushes, transforms, depths, or screen contexts.

At the time of this comparison, only the three shared cases were asserted;
the results below record the subsequent fixes.

## Circle callback and pen follow-up — 2026-11-18

The tested translation and shear callbacks now match the stock bitmaps and
four-call behavior, including the sampled depth case and the transformation
flag seen by callbacks. Round pen stamps match the sampled thickness 3 and 5
bitmaps and the thickness 3 depth case. Three deterministic custom-brush
cases, including a depth-buffer case, also matched stock pixel counts,
weighted sums, and hashes. The regression target checks these cases, collision
handling, and continued processing after an oversized pen.

At this stage the bridge retained its projective fourth-row behavior, which
differs from stock; see the follow-up below. Very large or costly stamps can
be skipped under the bridge's raster work limit. These samples do not
establish parity for every brush, depth mode, or transformation.

## Large pen and non-affine callback follow-up — 2026-11-18

The width-64 pen sample now matches the stock count, weighted sum, and bitmap
hash: 4143 / 297056676 / 1450752205. Stock converts each floating-point line
endpoint toward zero after adding the center; rounding a symmetric radius
produced the earlier difference. The circle path also identifies the default
transform without calling a user callback as a probe. Custom translation with
a non-affine fourth matrix row now receives four calls per circle, including
the sampled depth-buffer case. The projective behavior was retained at this
stage and is addressed below.

## Default matrix transform follow-up — 2026-11-18

Stock `Mat4x4MulXYZ` ignores the fourth matrix row. The sprite bridge now does
the same by default, including for circles, points, lines, rectangles, text,
splines, and meshes. A regression compares the rendered results and depth
buffers with an identity fourth row, each nonzero coefficient, and a zero
final element. The
earlier circle sample now matches the stock bitmap: 59 pixels, weighted sum
639184, hash 1423538987.

The previous homogeneous clipping and projection implementation remains an
optional ARM64 extension; `SpriteProjectiveSet(dc, TRUE)` enables it for a
single drawing context. This is not stock ZealOS behavior. Its transform and
symmetry tests explicitly enable it, then restore the stock-compatible
default. `DCCopy` copies the setting and `DCReset` does not clear it. Alias
behavior depends on the implementation: the bootstrap `DCAlias` resets the
flags. Call `SpriteProjectiveSet(dc, FALSE)` to disable the setting.

## Oversized circle work slices — 2026-11-18

For default and affine-transformed packed circles, exceeding the work slice
now yields and continues drawing instead of dropping the circle. The stock
x86 guest and ARM64 both produced 11900 pixels, weighted sum 853551307, and
hash 860240067 for the radius-10, width-100 sample, both plain and under an
identity transform. With a near depth-buffer circle followed by a farther
circle, both produced 11900 pixels, sum 365807703, and hash 1595807827.

At this stage pens wider than 690 retained their limit; the follow-up below
addresses that case. Oversized custom brushes, radii above 4096, optional
projective circles, and work caps in other sprite operations retain their
prior behavior and need separate handling and stock comparisons.

## Long sprite streams — 2026-11-18

`Sprite3` now processes a complete zero-terminated stream rather than stopping
after 4096 records. The ARM64 guest and a disposable stock x86 guest both
rendered a following point after 4095, 4096, and 8192 color records. Long
streams yield periodically to let other tasks run.

Like stock `Sprite3`, the pointer-only API requires a valid terminating
record; it has no supplied byte length with which to validate malformed input.
An additional 480000-move packed point path now continues through its work
slice and renders its following point; the fixture returned 42 on stock x86
and ARM64. A nearly full bitmap slice followed by a small ellipse and point
also returned 42 on both systems after the ellipse path was taught to yield
and start a fresh slice.

## Oversized bitmap work slices — 2026-11-18

Packed bitmap records yield between rows as needed and continue in source
order. An 800×601 mostly transparent, clipped bitmap with a visible last
texel followed by a point record checks that bitmap drawing restores the
active color; both ARM64 and a disposable stock x86 V2.03.120 guest returned
42. A custom-transform test also verifies ARM64's two nontransparent texels
are processed once each and in order across the slice boundary. This differs
from stock: the same fixture called the transform three times for the bitmap
corners. Depth-buffered bitmap parity and every clipping mode have not been
established. The fixed 4096-pixel dimension ceiling is also removed; row
processing yields within very wide rows. Stock x86 and ARM64 both passed
4097×1, 8×4097, and 480001×1 clipped bitmap checks, each followed by a point.

## Wide thickness records — 2026-11-18

Packed `SPT_THICK` records no longer reject widths above 64. A width-100
circle record produced 11900 pixels, sum 853551307, and hash 860240067 on
both stock x86 and ARM64. Under transformation, ARM64 now applies the stock
Q32.32 `r_norm` thickness scaling; its identity-matrix regression uses a
scale of two. Oversized custom brushes and radii retain separate limits.

## Very large circle pens — 2026-11-18

Circle pens wider than 690 now clip pixel work to the viewport and yield
within each stamp. A clipped width-691 circle matched stock x86: 1078 pixels,
weighted sum 15292193, hash 250351868. Additional stock-derived checks cover
offscreen and blank-context nearest measurements and depth-buffer extents.
For measurement flags, every pen row must still be visited to preserve stock
semantics; extremely wide pens can therefore take a long time. Screen-context
measurements and arbitrary transforms have not been exhaustively compared.
For an on-top screen context with nonzero task origin and scroll, the stock
x86 and ARM64 bitmaps matched at 1093 pixels, sum 17871651, and hash
528004153, both with and without a depth buffer.

## Remaining sprite limits and differences

The changes above do not remove every limit. Circle radii above 4096,
oversized custom brushes, optional projective circles, and size or work caps
for several other record types remain. In particular, sprite flood fill can
stop at its work limit, and its current framebuffer-based traversal does not
match stock offscreen CDC behavior. Yielding mid-fill can also allow the
compositor to change the data being traversed; a safe fix requires addressing
the backing-store and traversal semantics, rather than only raising the cap.

## Packed mesh comparison fixture setup — 2026-12-26

The combined packed-record comparison now explicitly sets `dc->lighting =
NULL` before rendering. `DCNew` installs the stock `DCLighting` callback by
default; the fixture's flat, back-facing triangle is therefore shaded black
under the default callback, which made its generic “must draw nonzero pixels”
assertion invalid. Disabling lighting keeps this comparison focused on packed
record decoding and raster geometry. It does not claim default mesh-lighting
parity, which remains a separate nondeterministic, probabilistically dithered
comparison.

`FW_VARS_IN=build/edk2-vars.fd make check-sprite-packed` passed after this
fixture correction. The combined fixture produced counts / weighted sums /
hashes of 231 / 1543157 / 132320437 for the mesh and 231 / 1756601 / 767223971
for the shiftable mesh; all asserted stock shape samples and the added depth,
transform, and circle regression cases passed.
