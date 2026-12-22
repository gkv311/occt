OIT math (rasterization) {#specification__oit_math}
===================================================
@tableofcontents

@section oit_preface Preface

Alpha blending is inherently non-commutative: blending a fragment over the framebuffer depends on the order of primitives.
Classical sorting of geometry back-to-front resolves this only between objects and is not able to sort fragments of a single triangle mesh or intersections within a single primitive.
**Order-Independent Transparency** (**OIT**) methods solve the fragment ordering problem by accumulating all transparent fragments into additional
framebuffers (render targets) with a *commutative* blending operator, and resolving the final image in a post-pass.

OCCT 3D Viewer implements three methods of handling transparency (apart from Ray-Tracing), selectable by `Graphic3d_RenderTransparentMethod`:

 1. Unordered alpha blending (basic blend operator without sorting within primitives).
 2. **Weighted Blended OIT** (McGuire and Bavoil, 2013) - statistical approximation.
 3. **Moment-based OIT** (Peters and Klein, 2017) - per-pixel transmittance estimation.
 4. **Depth Peeling** (dual depth peeling) - exact image of sorted layers.

This article describes the math underneath transparency rendering in OCCT 3D Viewer and its GLSL programs (`Graphic3d_ShaderManager`, `Shaders/DeclarationsImpl.glsl`).
The methods 2, 3 and 4 share the same OIT accumulation framebuffer pair (two additional color attachments attached to the scene framebuffer), while depth peeling uses its own ping-pong framebuffers.

@section oit_notation Notation

|  |  |  |
|-:|:-|:-|
| \f$\boldsymbol{C}\f$ | fragment color (linear RGB) | |
| \f$\alpha\f$ | fragment opacity | \f$[0, 1]\f$ |
| \f$z\f$ | window-space depth of fragment | \f$[0, 1]\f$; 0 near, 1 far |
| \f$f\f$ | depth factor (rendering parameter) | \f$[0, 1]\f$ |
| \f$T(z)\f$ | transmittance seen up to depth \f$z\f$ | \f$[0, 1]\f$ |
| \f$\tau = -\log(1-\alpha)\f$ | optical depth of a fragment | \f$[0, +\infty)\f$ |
| \f$b_k\f$ | \f$k\f$-th moment of optical depth | \f$\sum_i \tau_i z_i^k\f$ |

@section oit_compositing Compositing operator

For a list of transparent fragments \f$i\f$ sorted back-to-front, the physically correct result of blending onto an opaque background is defined by the *over* compositing operator in premultiplied form:

\f[\boldsymbol{C}_{out} = \boldsymbol{C}_n \alpha_n + \boldsymbol{C}_{in} T_n,\quad T_n = (1 - \alpha_n) T_{n-1},\quad T_0 = 1\f]

The transmittance of the whole pixel equals to the product of per-fragment transmittances \f$\prod_i (1 - \alpha_i)\f$, or equivalently, the exponential of the negative sum of optical depths:

\f[T_{total} = \prod_i (1 - \alpha_i) = \exp\left(-\sum_i \tau_i\right)\f]

The over operator is *non-commutative* but *associative*, which is the property exploited by OIT methods: fragments are accumulated in arbitrary order with a commutative blend operator, and the ordering information is recovered in the resolve pass.
Exact ordering recovery requires \f$O(n)\f$ memory per pixel per fragment (A-buffer, per-pixel linked lists); the methods below trade exactness for a fixed memory budget.

@section oit_weighted_blended Weighted Blended OIT

Weighted Blended OIT (McGuire and Bavoil, "Weighted Blended Order-Independent Transparency", JCGT 2013) approximates the over operator with a weighted average, motivated by an observation that nearby and high-coverage surfaces dominate the image.

**Accumulation pass** (RGBA16F pair in OCCT; blending `GL_ONE, GL_ONE`):

\f[C_{acc} = \sum_i \boldsymbol{C}_i\, \alpha_i\, w(z_i, \alpha_i),\quad A_{acc} = \sum_i \alpha_i\, w(z_i, \alpha_i)\f]

with the weight function

\f[w(z, \alpha) = \alpha \cdot \mathrm{clamp}\left(10^{2}\left(1 - z\cdot f\right)^{3},\ 10^{-2},\ 10^{2}\right)\f]

where \f$f\f$ is `occOitDepthFactor` rendering parameter clamped to \f$[0, 1]\f$, and the alpha channel of the accumulation buffer stores \f$A_{acc}\f$.
The color is accumulated in premultiplied form \f$\boldsymbol{C}_i \alpha_i\f$ to make the sum commutative.

**Resolve pass** divides the accumulated premultiplied color by the total weight (the weight buffer is sampled with `max(w, 10^-5)` to avoid division by zero on empty pixels):

\f[\boldsymbol{C}_{out} = \frac{C_{acc}}{\max(A_{acc}, 10^{-5})},\quad \alpha_{out} = A_{acc}\f]

and the result is blended onto the opaque scene with `GL_ONE, GL_SRC_ALPHA`.

The method is an approximation: it does not compute transmittance, and the weights are a heuristic (non-physical); fragments behind the near opaque surface still contribute color.
In exchange it requires only two half-float attachments, adds no geometry processing overhead, and is compatible with MSAA (sample weighting via `GL_OES_sample_variables` / `GL_ARB_sample_shading`).

@section oit_moment_based Moment-based OIT

Moment-based OIT (Peters and Klein, "Moment-Based Order-Independent Transparency", I3D 2018) estimates the per-fragment transmittance \f$T(z)\f$ from moments of optical depth accumulated per pixel.
OCCT implements a 4-moment variant with a symmetric two-node transmittance mapping.

**Accumulation pass.** Each transparent fragment with opacity \f$\alpha\f$ and depth \f$z\f$ computes its optical depth

\f[\tau = -\log(\max(1 - \alpha, 10^{-5}))\f]

and adds its four moments of optical depth to the moment buffer (RGBA32F; blending `GL_ONE, GL_ONE`):

\f[b_k \mathrel{+}= \tau\, z^{k},\quad k \in \{0, 1, 2, 3\}\f]

The accumulation is exact and commutative; single-precision floating point is required to accumulate a large number of fragments without noticeable drift (hence `GL_EXT_float_blend` on OpenGL ES for blending into fp32 targets).
The zeroth moment gives the exact total transmittance of the pixel \f$T_{total} = \exp(-b_0)\f$.

**Ordered color pass.** While rendering each fragment, the moments buffer is sampled (via `texelFetch`) and the *reduced moments* - the moments of all other fragments of the pixel, excluding the contribution of this fragment itself - are recovered:

\f[B_0 = b_0 - \tau,\quad B_1 = b_1 - \tau z,\quad B_2 = b_2 - \tau z^2\f]

The reduced moments define the mass \f$B_0\f$ (total optical depth of occluders), their mean and variance:

\f[\mu = \frac{B_1}{B_0},\quad \sigma^2 = \max\left(\frac{B_2}{B_0} - \mu^2,\ 0\right)\f]

The occluded fraction of the mass \f$B_0\f$ at depth \f$z\f$ is estimated by distributing the mass over a symmetric two-node quadrature with nodes \f$\mu \pm \sigma\f$,
each carrying half of the mass spread over its Voronoi cell boundaries \f$\mu \pm 2\sigma\f$:

\f[\mathrm{occ}(z) = \frac{B_0}{2}\, \mathrm{clamp}\left(\frac{z - c_0}{\max(\mu - c_0, \epsilon)},\ 0,\ 1\right) + \frac{B_0}{2}\, \mathrm{clamp}\left(\frac{z - \mu}{\max(c_1 - \mu, \epsilon)},\ 0,\ 1\right)\f]

\f[c_0 = \max(\mu - 2\sigma,\ 0),\quad c_1 = \min(\mu + 2\sigma,\ 1)\f]

Degenerate cases:
- fragments at the far plane (\f$z = 1\f$) are treated as occluded by the whole mass;
- zero variance (\f$\sigma < \epsilon\f$, e.g. a single occluder) degenerates into a step function at \f$\mu\f$: \f$\mathrm{occ} = B_0\f$ if \f$\mu < z\f$ else 0;
- the result is clamped to \f$[0, B_0]\f$.

The per-fragment transmittance and the premultiplied ordered color are

\f[T_{frag} = \exp(-\mathrm{occ}(z)),\quad \boldsymbol{C}_{out} = \boldsymbol{C}\,\alpha\, T_{frag}\f]

accumulated additively (`GL_ONE, GL_ONE`) into the ordered color buffer (RGBA16F).
The ordered color buffer is zeroed on each accumulation pass start, and the moments attachment is detached from the framebuffer during this pass to avoid a texture feedback loop (the moments are read via a texture unit).

**Compositing pass** draws a full-screen quad over the opaque scene combining the ordered color with the exact total transmittance (blending `GL_ONE, GL_SRC_ALPHA`):

\f[\boldsymbol{C}_{final} = \boldsymbol{C}_{ordered},\quad \alpha_{final} = \exp(-\max(b_0, 0))\f]

The method is exact for transmittance and produces plausible inter-fragment ordering; the 4-moment / two-node approximation is robust in single precision
(the reference implementation of the paper uses more moments and rational-polynomial fitting to squeeze quality out of 16-bit storage).
MSAA is incompatible with this method and gets disabled automatically.

@section oit_depth_peeling Depth Peeling

Dual Depth Peeling renders the transparent geometry in a sequence of *layers* of fragments between two depth buffers (near/far), thus computing an exact result without sorting fragments inside a primitive.
OCCT implements the dual depth peeling variant (Bavoil and Myers, "Order Independent Transparency with Dual Depth Peeling", 2008)
which peels the front and the back layers simultaneously using ping-pong framebuffers and `GL_MAX` blending for the depth pairs.

A fragment belongs to the current layer if its depth lies within \f$[near, far]\f$ of the previous pass; fragments strictly behind the far depth are scheduled for the next pass (encoded as a new near/far depth pair).

**Front-to-back blending of the front layer** (premultiplied form):

\f[\boldsymbol{C}' = \boldsymbol{C} + T\, \alpha\, \boldsymbol{C}_{layer},\quad T' = T\, (1 - \alpha)\f]

**Back layers** are accumulated per pass and blended front-to-back afterwards (`GL_ONE, GL_ONE_MINUS_SRC_ALPHA`).
The iteration stops when no fragments are scheduled for the next layer or the maximum number of passes (rendering parameter) is exhausted.
Each pass captures one front and one back layer, so the result is exact only while the total number of transparent layers does not exceed twice the number of passes;
fragments beyond this capacity (within the remaining depth range) are discarded and do not contribute to the image.

The method computes an exact image (up to the limited number of layers), but its cost grows linearly with the number of transparent depth layers, making it the slowest option; MSAA is incompatible with it in OCCT.
