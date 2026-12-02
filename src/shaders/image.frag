#version 440

// Output stage of the colour pipeline (docs/PLAN.md §6.2). Image textures hold
// linear scRGB (BT.709 primaries, 1.0 = SDR reference white), premultiplied.
// Overlay textures hold sRGB-encoded UI pixels, premultiplied.
// color::applyOutputStage() (src/color.cpp) is the CPU reference of the image path.
// Overlay quads draw without blending: they work out the image underneath again (same texture,
// same coordinates) and lay every overlay up to their own over it as SDR does (D-49).

layout(location = 0) in vec2 v_texcoord;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform Params {
    mat4 clipCorrection;
    vec4 adjust; // x: exposure multiplier, y: output units per working unit, z: output peak, w: unused
    vec4 tone;   // x: nits per output unit, y: content peak (output units; <= peak: clip, no tone mapping),
                 // z: PQ(content peak in nits), w: PQ(output peak) / PQ(content peak)
    vec4 background; // rgb: what translucent image pixels composite over (linear, output units)
    vec4 checker;    // xy: checkerboard cells across the texture; z: 1 = on (image layer only)
    vec4 checkerColour; // rgb: colour of every other cell (linear, output units)
    ivec4 modes; // x: 0 SDR sRGB, 1 linear scRGB/EDR, 2 PQ BT.2020; y: unused; z: clip warning;
                 // w: 1 = framebuffer rows count from the bottom (OpenGL)
    vec4 outside;   // rgb: the window background where there is no image (linear, output units)
    vec4 imageRect; // the image on screen, device pixels: x, y, width, height (width 0: none)
    vec4 uvMap;     // xy: texture coordinates at imageRect's top-left; zw: their change per pixel along x
    vec4 uvMapY;    // xy: their change per pixel along y; z: target height in pixels
    vec4 layers[12]; // overlay rectangles, device pixels (width 0: absent), in drawing order
    vec4 detailRect; // the zoom's detail in the image's texture coordinates: x, y, width, height (width 0: none)
    // The color picker (D-115), device pixels: its loupe (width 0: none), which shows loupeCentre.z
    // squares a side, one texel each, the texel at loupeCentre.xy (texture coordinates of its centre;
    // < 0: no image) in the middle and loupeStep's xy (zw) from one square to the next along x (y);
    // the swatch of that texel; the swatch of pickedColour (linear, premultiplied, working units;
    // alpha < 0: nothing picked). Checks of loupeCentre.w pixels where there is no image.
    vec4 loupeRect;
    vec4 loupeStep;
    vec4 loupeCentre;
    vec4 currentRect;
    vec4 pickedRect;
    vec4 pickedColour;
    // The magnifier (D-125), device pixels: lens.xy its centre, lens.z its radius, lens.w how many
    // times larger than the view it shows the image (0: none); lensRing.x the width of the ring at its
    // edge, lensRing.y its grey (sRGB-encoded) and lensRing.z its opacity, lensRing.w the width of the
    // dark line outside the ring; lensTexture.xy the image texture's size in texels, lensTexture.zw
    // the zoom's detail's (D-126).
    vec4 lens;
    vec4 lensRing;
    vec4 lensTexture;
    // The grid lines (D-132): grid.x the parts the image's width and height are each cut into (< 2: none),
    // grid.y a line's width and grid.z a dash's length, device pixels.
    vec4 grid;
};

layout(binding = 1) uniform sampler2D tex; // the image
layout(binding = 2) uniform sampler2D overlay0;
layout(binding = 3) uniform sampler2D overlay1;
layout(binding = 4) uniform sampler2D overlay2;
layout(binding = 5) uniform sampler2D overlay3;
layout(binding = 6) uniform sampler2D overlay4;
layout(binding = 7) uniform sampler2D overlay5;
layout(binding = 8) uniform sampler2D overlay6;
layout(binding = 9) uniform sampler2D overlay7;
layout(binding = 10) uniform sampler2D overlay8;
layout(binding = 11) uniform sampler2D overlay9;
layout(binding = 12) uniform sampler2D overlay10;
layout(binding = 13) uniform sampler2D overlay11;
layout(binding = 14) uniform sampler2D detail; // the zoom's detail: part of the image drawn again at the scale shown

const int MODE_SDR = 0;
const int MODE_SCRGB = 1;
const int MODE_PQ = 2;

const float PQ_M1 = 2610.0 / 16384.0;
const float PQ_M2 = 2523.0 / 4096.0 * 128.0;
const float PQ_C1 = 3424.0 / 4096.0;
const float PQ_C2 = 2413.0 / 4096.0 * 32.0;
const float PQ_C3 = 2392.0 / 4096.0 * 32.0;

// The sRGB curve on both sides of [0, 1] (HDR content and negative scRGB under a panel).
vec3 srgbEncodeExtended(vec3 x)
{
    vec3 a = abs(x);
    return sign(x) * mix(1.055 * pow(a, vec3(1.0 / 2.4)) - 0.055, 12.92 * a, vec3(lessThanEqual(a, vec3(0.0031308))));
}

vec3 srgbDecodeExtended(vec3 x)
{
    vec3 a = abs(x);
    return sign(x) * mix(pow((a + 0.055) / 1.055, vec3(2.4)), a / 12.92, vec3(lessThanEqual(a, vec3(0.04045))));
}

vec3 pqEncode(vec3 nits)
{
    vec3 y = pow(clamp(nits / 10000.0, 0.0, 1.0), vec3(PQ_M1));
    return pow((PQ_C1 + PQ_C2 * y) / (1.0 + PQ_C3 * y), vec3(PQ_M2));
}

float pqDecode(float e)
{
    float p = pow(clamp(e, 0.0, 1.0), 1.0 / PQ_M2);
    return 10000.0 * pow(max(p - PQ_C1, 0.0) / (PQ_C2 - PQ_C3 * p), 1.0 / PQ_M1);
}

// Linear BT.709 -> linear BT.2020 (ITU-R BT.2087), column-major, and back.
const mat3 BT709_TO_BT2020 = mat3(0.6274039, 0.0690973, 0.0163914,
                                  0.3292830, 0.9195404, 0.0880133,
                                  0.0433131, 0.0113623, 0.8955953);
const mat3 BT2020_TO_BT709 = mat3(1.6604910, -0.1245505, -0.0181507,
                                  -0.5876411, 1.1328999, -0.1005789,
                                  -0.0728499, -0.0083494, 1.1187296);

// A texel of the image (premultiplied) shown over `under`: linear, output units, before the encoding.
vec3 shade(vec4 texel, vec3 under)
{
    float alpha = texel.a;
    vec3 rgb = alpha > 0.0 ? texel.rgb / alpha : vec3(0.0);
    rgb *= adjust.x * adjust.y;

    float peak = adjust.z;
    bool altered;
    if (tone.y > peak) {
        // ITU-R BT.2390 EETF (zero black levels) on max(R,G,B), hue preserved by scaling all components.
        float m = max(rgb.r, max(rgb.g, rgb.b));
        float e1 = pqEncode(vec3(m * tone.x)).x / tone.z;
        float knee = max(1.5 * tone.w - 0.5, 0.0);
        altered = e1 > knee;
        if (altered) {
            float t = min((e1 - knee) / (1.0 - knee), 1.0);
            float t2 = t * t;
            float t3 = t2 * t;
            float e2 = (2.0 * t3 - 3.0 * t2 + 1.0) * knee + (t3 - 2.0 * t2 + t) * (1.0 - knee)
                     + (-2.0 * t3 + 3.0 * t2) * tone.w;
            rgb *= pqDecode(e2 * tone.z) / (m * tone.x);
        }
    }
    // The peak limits the display: in BT.2020 for scRGB/EDR and PQ, whose gamuts are wider
    // than BT.709, so that wide-gamut colours below the peak are not cut (color.cpp).
    bool wide = modes.x == MODE_SCRGB || modes.x == MODE_PQ;
    if (wide)
        rgb = BT709_TO_BT2020 * rgb;
    if (tone.y <= peak)
        altered = any(greaterThan(rgb, vec3(peak)));
    rgb = min(rgb, vec3(peak));
    if (wide)
        rgb = BT2020_TO_BT709 * rgb;
    if (modes.z != 0 && altered)
        rgb = vec3(peak, 0.0, peak);

    // Composite in linear light, so alpha means the same in every output encoding (F6).
    return rgb * alpha + under * (1.0 - alpha);
}

// What the image shows at texture coordinates `uv`: linear, output units, before the encoding.
vec3 displayed(vec2 uv)
{
    // The image; where the zoom's detail covers it, the detail (D-93). Both are read on every
    // pixel, so the image's mipmaps get well-defined derivatives.
    vec4 texel = texture(tex, uv);
    vec2 duv = (uv - detailRect.xy) / max(detailRect.zw, vec2(1e-9));
    vec4 fine = texture(detail, duv);
    if (detailRect.z > 0.0 && all(greaterThanEqual(duv, vec2(0.0))) && all(lessThanEqual(duv, vec2(1.0))))
        texel = fine;
    // The checkerboard only chooses what lies underneath; color::applyOutputStage()
    // composites over the plain background, which is what the harness checks.
    vec3 under = background.rgb;
    if (checker.z > 0.5) {
        vec2 cell = floor(uv * checker.xy); // float maths: legacy GLSL targets lack integer '&'
        if (mod(cell.x + cell.y, 2.0) >= 1.0)
            under = checkerColour.rgb;
    }
    return shade(texel, under);
}

bool within(vec2 p, vec4 r)
{
    // Pixel centres on the top or left edge are in, on the bottom or right edge out, as the
    // rasteriser decides for the image quad.
    return r.z > 0.0 && p.x >= r.x && p.x < r.x + r.z && p.y >= r.y && p.y < r.y + r.w;
}

// The color picker's checks: what shows where there is no image, and under translucent colours.
vec3 pickerChecks(vec2 p)
{
    vec2 cell = floor(p / loupeCentre.w);
    return mod(cell.x + cell.y, 2.0) >= 1.0 ? checkerColour.rgb : background.rgb;
}

// One texel at its centre, unfiltered and from the full-size level (textureLod: these pixels are
// not the image's own neighbours), over the checks; the checks alone outside the image.
vec3 pickerTexel(vec2 uv, vec3 under)
{
    vec4 texel = textureLod(tex, uv, 0.0);
    bool inside = all(greaterThanEqual(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)));
    return inside ? shade(texel, under) : under;
}

// The color picker's loupe and swatches at `p`; alpha 0 outside them.
vec4 picker(vec2 p)
{
    if (loupeRect.z <= 0.0)
        return vec4(0.0);
    vec3 under = pickerChecks(p);
    if (within(p, loupeRect)) {
        vec2 square = floor((p - loupeRect.xy) / (loupeRect.zw / loupeCentre.z)) - floor(loupeCentre.z / 2.0);
        return vec4(pickerTexel(loupeCentre.xy + square.x * loupeStep.xy + square.y * loupeStep.zw, under), 1.0);
    }
    if (within(p, currentRect))
        return vec4(pickerTexel(loupeCentre.xy, under), 1.0);
    if (within(p, pickedRect))
        return vec4(pickedColour.a < 0.0 ? under : shade(pickedColour, under), 1.0);
    return vec4(0.0);
}

vec3 overUi(vec3 under, vec4 ui, bool present);

// The cut of `parts` along an axis of `length` pixels from `start` nearest the pixel centre `x`: 1 when
// its line, `width` whole pixels about the cut, covers x; the cuts at the edges have none.
float onCut(float x, float start, float length, float parts, float width)
{
    float k = clamp(floor((x - start) / length * parts + 0.5), 1.0, parts - 1.0);
    float first = floor(start + k * length / parts - 0.5 * width + 0.5); // the line's first pixel column (row)
    return x >= first && x < first + width ? 1.0 : 0.0;
}

// The grid lines (D-132) over the image at `p` (a pixel centre): dashes of grid.z pixels, white and black
// in turn from the image's top (a column) or left edge (a row), as the interface draws them (white at SDR
// white); a column where both cross.
vec3 gridded(vec2 p, vec3 rgb)
{
    if (grid.x < 2.0 || !within(p, imageRect))
        return rgb;
    float along;
    if (onCut(p.x, imageRect.x, imageRect.z, grid.x, grid.y) > 0.5)
        along = p.y - imageRect.y;
    else if (onCut(p.y, imageRect.y, imageRect.w, grid.x, grid.y) > 0.5)
        along = p.x - imageRect.x;
    else
        return rgb;
    float white = mod(floor(along / grid.z), 2.0) < 1.0 ? 1.0 : 0.0;
    return overUi(rgb, vec4(vec3(white), 1.0), true);
}

// The image, or the window's background beyond it, as the view shows it at `p` (device pixels), the
// grid lines over the image.
vec3 viewAt(vec2 p)
{
    vec2 d = p - imageRect.xy;
    vec3 rgb = displayed(uvMap.xy + d.x * uvMap.zw + d.y * uvMapY.xy);
    return within(p, imageRect) ? gridded(p, rgb) : outside.rgb;
}

// Coverage of the band from radius a to b at the distance r, its edges antialiased over a pixel.
float band(float r, float a, float b)
{
    return clamp(r - a + 0.5, 0.0, 1.0) * clamp(b - r + 0.5, 0.0, 1.0);
}

// The magnifier (D-125) at `p` over `rgb`, what the view shows there: within the lens, the point of
// the view it enlarges, each texel a square (its centre, from the full-size level: these pixels are
// not the view's neighbours), or the zoom's detail where it covers that point (an SVG drawn again at
// the scale shown, finer than its texture), each of its texels a square likewise (D-126), through the
// image's output stage; at its edge a ring in the interface's grey with a dark line outside it, seen
// over any image.
vec3 lensed(vec2 p, vec3 rgb)
{
    if (lens.w <= 0.0)
        return rgb;
    vec2 d = p - lens.xy;
    float r = length(d);
    if (r > lens.z + lensRing.w + 1.0)
        return rgb;
    vec2 q = lens.xy + d / lens.w;
    vec2 dq = q - imageRect.xy;
    vec2 uv = uvMap.xy + dq.x * uvMap.zw + dq.y * uvMapY.xy;
    vec2 size = max(lensTexture.xy, vec2(1.0));
    vec2 texel = (floor(uv * size) + 0.5) / size;
    vec3 under = background.rgb;
    if (checker.z > 0.5) {
        vec2 cell = floor(texel * checker.xy);
        if (mod(cell.x + cell.y, 2.0) >= 1.0)
            under = checkerColour.rgb;
    }
    vec2 duv = (uv - detailRect.xy) / max(detailRect.zw, vec2(1e-9));
    bool fine = detailRect.z > 0.0 && all(greaterThanEqual(duv, vec2(0.0))) && all(lessThanEqual(duv, vec2(1.0)));
    vec2 detailSize = max(lensTexture.zw, vec2(1.0));
    vec2 detailTexel = (floor(duv * detailSize) + 0.5) / detailSize;
    vec4 seen = fine ? textureLod(detail, detailTexel, 0.0) : textureLod(tex, texel, 0.0);
    vec3 inner = within(q, imageRect) ? shade(seen, under) : outside.rgb;
    rgb = mix(rgb, inner, clamp(lens.z - r + 0.5, 0.0, 1.0));
    rgb = overUi(rgb, vec4(0.0, 0.0, 0.0, 0.6 * band(r, lens.z, lens.z + lensRing.w)), true);
    float ring = band(r, lens.z - lensRing.x, lens.z) * lensRing.z;
    return overUi(rgb, vec4(vec3(lensRing.y * ring), ring), true);
}

vec3 encodeOutput(vec3 rgb)
{
    if (modes.x == MODE_SCRGB)
        return rgb; // negative components keep colours outside BT.709
    if (modes.x == MODE_PQ)
        return pqEncode(max(BT709_TO_BT2020 * rgb, vec3(0.0)));
    return srgbEncodeExtended(clamp(rgb, 0.0, 1.0));
}

// A UI pixel over `under` as SDR shows it (D-49): blended in sRGB-encoded values relative to
// SDR white, whatever the output; brighter content underneath follows the same curve.
vec3 overUi(vec3 under, vec4 ui, bool present)
{
    if (!present)
        return under;
    vec3 encoded = ui.rgb + srgbEncodeExtended(under / adjust.y) * (1.0 - ui.a);
    return srgbDecodeExtended(encoded) * adjust.y;
}

void main()
{
    vec2 p = vec2(gl_FragCoord.x, modes.w != 0 ? uvMapY.z - gl_FragCoord.y : gl_FragCoord.y);
    if (v_texcoord.x > -0.5) { // the image quad: coordinates in [0, 1]
        fragColor = vec4(encodeOutput(gridded(p, displayed(v_texcoord))), 1.0);
        return;
    }
    // Overlay quad number `layer` (its texture coordinates carry -1 - layer); after the twelve layers,
    // the magnifier's quad (D-125), drawn over the image and under every layer.
    int layer = int(-v_texcoord.x + 0.5) - 1;
    // Every texture is read on every pixel of the quad (the same branch for all of them, so the
    // image's mipmaps get well-defined derivatives); the rectangles choose what counts.
    vec3 rgb = lensed(p, viewAt(p));
    if (layer >= 12) {
        fragColor = vec4(encodeOutput(rgb), 1.0);
        return;
    }
    vec4 ui0 = texture(overlay0, (p - layers[0].xy) / max(layers[0].zw, vec2(1.0)));
    vec4 ui1 = texture(overlay1, (p - layers[1].xy) / max(layers[1].zw, vec2(1.0)));
    vec4 ui2 = texture(overlay2, (p - layers[2].xy) / max(layers[2].zw, vec2(1.0)));
    vec4 ui3 = texture(overlay3, (p - layers[3].xy) / max(layers[3].zw, vec2(1.0)));
    vec4 ui4 = texture(overlay4, (p - layers[4].xy) / max(layers[4].zw, vec2(1.0)));
    vec4 ui5 = texture(overlay5, (p - layers[5].xy) / max(layers[5].zw, vec2(1.0)));
    vec4 ui6 = texture(overlay6, (p - layers[6].xy) / max(layers[6].zw, vec2(1.0)));
    vec4 ui7 = texture(overlay7, (p - layers[7].xy) / max(layers[7].zw, vec2(1.0)));
    vec4 ui8 = texture(overlay8, (p - layers[8].xy) / max(layers[8].zw, vec2(1.0)));
    vec4 ui9 = texture(overlay9, (p - layers[9].xy) / max(layers[9].zw, vec2(1.0)));
    vec4 ui10 = texture(overlay10, (p - layers[10].xy) / max(layers[10].zw, vec2(1.0)));
    vec4 ui11 = texture(overlay11, (p - layers[11].xy) / max(layers[11].zw, vec2(1.0)));
    rgb = overUi(rgb, ui0, layer >= 0 && within(p, layers[0]));
    // The color picker's panel (layer 1) shows the image's colours in its holes.
    vec4 picked = picker(p);
    if (layer >= 1 && picked.a > 0.5 && within(p, layers[1]))
        rgb = picked.rgb;
    rgb = overUi(rgb, ui1, layer >= 1 && within(p, layers[1]));
    rgb = overUi(rgb, ui2, layer >= 2 && within(p, layers[2]));
    rgb = overUi(rgb, ui3, layer >= 3 && within(p, layers[3]));
    rgb = overUi(rgb, ui4, layer >= 4 && within(p, layers[4]));
    rgb = overUi(rgb, ui5, layer >= 5 && within(p, layers[5]));
    rgb = overUi(rgb, ui6, layer >= 6 && within(p, layers[6]));
    rgb = overUi(rgb, ui7, layer >= 7 && within(p, layers[7]));
    rgb = overUi(rgb, ui8, layer >= 8 && within(p, layers[8]));
    rgb = overUi(rgb, ui9, layer >= 9 && within(p, layers[9]));
    rgb = overUi(rgb, ui10, layer >= 10 && within(p, layers[10]));
    rgb = overUi(rgb, ui11, layer >= 11 && within(p, layers[11]));
    fragColor = vec4(encodeOutput(rgb), 1.0);
}
