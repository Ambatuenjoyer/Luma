// Luma's own landscape: a mountain lake, ray traced once per time of day and saved as pictures.
// Because it is a real 3D scene, its shadows, reflections and depth are exact.
cbuffer C : register(b0) { float2 size; float2 jitter; float2 view; float horizon; float phase; float seed; float turn; float span; float only; };
// turn: where the middle of the picture looks. span: 1 for one picture across a portrait screen on the left and an ultrawide.
// only: 1 draws just the sky, which shows wherever the mountains slide away from it.
// view: angle in radians across the picture (x) and up it (y). horizon: its height, 0 bottom to 1 top.

float hash(float2 p) { uint2 q = uint2(int2(floor(p))); uint n = q.x * 1597334677u ^ q.y * 3812015801u; n = (n ^ (n >> 15)) * 2246822519u; n ^= n >> 13; n *= 3266489917u; n ^= n >> 16; return n * (1.0 / 4294967295.0); }
float3 noised(float2 x) { // value and slope
  float2 i = floor(x), f = frac(x), u = f * f * f * (f * (f * 6 - 15) + 10), du = 30 * f * f * (f * (f - 2) + 1);
  float a = hash(i), b = hash(i + float2(1, 0)), c = hash(i + float2(0, 1)), d = hash(i + 1);
  return float3(a + (b - a) * u.x + (c - a) * u.y + (a - b - c + d) * u.x * u.y, du * (float2(b - a, c - a) + (a - b - c + d) * u.yx));
}
float fbm(float2 p, int n) { float a = 0, b = .5; [loop] for (int i = 0; i < n; i++) { a += b * noised(p).x; p = mul(float2x2(.8, -.6, .6, .8), p) * 2.03; b *= .5; } return a; }

// Ground height in metres-like units. The lake is at 0.
float ground(float2 p, int octaves) {
  float2 q = p / 420 + float2(3.7, 11.3); float a = 0, b = 1; float2 d = 0;
  [loop] for (int i = 0; i < octaves; i++) { float3 n = noised(q); d += n.yz; a += b * n.x / (1 + dot(d, d)); b *= .5; q = mul(float2x2(.8, -.6, .6, .8), q) * 2; }
  float shore = length((p - float2(60, 430)) / float2(620, 300)) + (fbm(p / 130, 3) - .45) * .35;
  float rise = smoothstep(.95, 3.6, shore);
  float ridge = 1 + .55 * exp(-pow((p.x - 330) / 520, 2)) * smoothstep(900, 1900, p.y);
  return (shore - 1) * 22 + (a - .22) * 285 * rise * ridge;
}
float wood(float2 p, float h) { return smoothstep(2, 7, h) * smoothstep(175, 95, h + fbm(p / 60, 3) * 60) * smoothstep(.30, .42, fbm(p / 95 + 7, 3)); }
float trees(float2 p, float h) { // conifers, as cones standing on the ground
  float w = wood(p, h); if (w < .05) return 0;
  float best = 0; float2 c = floor(p / 5.5);
  [loop] for (int y = -1; y <= 1; y++) [loop] for (int x = -1; x <= 1; x++) {
    float2 k = c + float2(x, y); float r = hash(k + 91); if (r > w) continue;
    float2 o = (k + .5 + (float2(hash(k), hash(k + 37)) - .5) * .8) * 5.5; float tall = 7 + 8 * hash(k + 53);
    float l = length(p - o) / 2.7; if (l < 1) best = max(best, tall * (1 - l) );
  }
  return best;
}
float height(float2 p, int octaves, bool detail) { float h = ground(p, octaves); return detail ? h + trees(p, h) : h; }

static const float3 Suns[4] = { float3(.66, .235, .72), float3(.86, .13, .62), float3(-.62, .62, .12), float3(-.80, .10, .78) };
static float3 sun, light, zenith, low, glow, amb; static float night, haze;
void setup() {
  int k = (int)phase; sun = normalize(Suns[k]); night = k == 0;
  if (k == 0) { light = float3(.34, .46, .72) * .62; zenith = float3(.006, .010, .024); low = float3(.030, .050, .092); glow = float3(.06, .09, .15); amb = float3(.030, .045, .085); haze = .50; }
  if (k == 1) { light = float3(1.9, .92, .48); zenith = float3(.055, .085, .17); low = float3(.44, .27, .23); glow = float3(1.2, .52, .20); amb = float3(.09, .10, .15); haze = .50; }
  if (k == 2) { light = float3(1.9, 1.75, 1.5); zenith = float3(.075, .17, .34); low = float3(.36, .46, .56); glow = float3(.35, .32, .26); amb = float3(.15, .19, .25); haze = .34; }
  if (k == 3) { light = float3(1.5, .52, .36); zenith = float3(.030, .036, .10); low = float3(.34, .15, .20); glow = float3(1.1, .34, .16); amb = float3(.065, .06, .12); haze = .45; }
}
float3 sky(float3 d, bool full) {
  float up = max(d.y, 0), s = saturate(dot(d, sun));
  float3 c = lerp(low, zenith, 1 - exp(-up * 4.6));
  c += glow * (pow(s, 5) * .30 + pow(s, 40) * .35) * exp(-up * (night ? 1 : 3.0));
  float2 q = d.xz / (up + .14); // thin high clouds
  float cl = smoothstep(.50, .86, fbm(q * float2(.55, 1.25) + seed + fbm(q * .9, 4) * 1.1, 7)) * smoothstep(.02, .22, up);
  c = lerp(c, low * .9 + light * (.10 + .30 * pow(s, 3)), cl * (night ? .30 : .55));
  if (night && full) {
    float2 a = float2(atan2(d.x, d.z), asin(d.y)) * 310; float2 i = floor(a); float r = hash(i + 500);
    float2 o = .2 + .6 * float2(hash(i + 7), hash(i + 19)); float band = exp(-pow((d.x * .55 + d.y * .8 - .38) * 3.2, 2));
    float dust = fbm(a / 34, 6);
    float star = smoothstep(.985 - .035 * band * dust, 1, r) * smoothstep(.30, .0, length(frac(a) - o));
    c += star * lerp(float3(.7, .82, 1), float3(1, .88, .72), hash(i + 3)) * 1.5 * (1 - cl) * smoothstep(.02, .25, d.y);
    c += band * dust * dust * float3(.055, .062, .095) * smoothstep(.05, .4, d.y);
    // The moon: a lit ball with a few dark seas.
    float3 u = normalize(cross(float3(0, 1, 0), sun)), v = cross(sun, u); float2 m = float2(dot(d, u), dot(d, v)) / .021; float l = dot(m, m);
    if (dot(d, sun) > 0 && l < 1) { float3 n = float3(m, sqrt(1 - l)); float lit = smoothstep(-.05, .5, dot(n, normalize(float3(-.55, .25, .75)))); c = lerp(c, float3(.95, .97, 1) * (.62 + .5 * fbm(m * 2.2 + 4, 5)), lit * (1 - cl * .5)); }
    c += float3(.10, .13, .19) * exp(-sqrt(l) * .42) * .8;
  }
  return c;
}
float march(float3 o, float3 d, float t, float far, int steps, bool detail) {
  float last = t;
  [loop] for (int i = 0; i < steps; i++) {
    float3 p = o + d * t; if (d.y > 0 && p.y > 460) return -1;
    int oct = t < 700 ? 11 : 9; float gap = p.y - height(p.xz, oct, detail && t < 1500);
    if (gap < .0006 * t) { float a = last, b = t; [loop] for (int k = 0; k < 6; k++) { float m = (a + b) * .5; float3 q = o + d * m; if (q.y < height(q.xz, oct, detail && t < 1500)) b = m; else a = m; } return b; }
    last = t; t += clamp(gap * .32, .0009 * t + .05, 40); if (t > far) return -1;
  }
  return -1;
}
float shade(float3 p) { // soft shadow towards the sun or moon
  float s = 1, t = 3;
  [loop] for (int i = 0; i < 90; i++) { float3 q = p + sun * t; if (q.y > 420) break; float g = q.y - ground(q.xz, 8); s = min(s, 14 * g / t); if (s < .01) return 0; t += clamp(g * .5, 2.5, 60); }
  return smoothstep(0, 1, s);
}
float3 fog(float3 c, float3 o, float3 d, float t) {
  float b = .010, y = abs(d.y) < 1e-4 ? 1e-4 : d.y; // mist lying in the valley, haze further out
  float mist = .0024 * exp(-max(o.y, 0) * b) * (1 - exp(-t * y * b)) / (y * b);
  float thick = .55 + .9 * fbm((o + d * min(t, 1600)).xz / 240 + seed, 4);
  float f = 1 - exp(-(mist * thick + t * .00016) * haze);
  float s = pow(saturate(dot(d, sun)), 6); float3 col = low * .62 + glow * s * .20;
  return lerp(c, col, saturate(f));
}
float3 land(float3 o, float3 d, float t, bool detail) {
  float3 p = o + d * t; float e = .0009 * t + .02; int oct = 12; bool tr = detail && t < 1500;
  float h0 = ground(p.xz, oct), tree = tr ? trees(p.xz, h0) : 0;
  float3 g = normalize(float3(ground(p.xz - float2(e, 0), oct) - ground(p.xz + float2(e, 0), oct), 2 * e, ground(p.xz - float2(0, e), oct) - ground(p.xz + float2(0, e), oct)));
  float w = wood(p.xz, h0); float3 n = g, c = lerp(float3(.075, .072, .072), float3(.12, .11, .10), fbm(p.xz / 9, 4));
  c = lerp(c, float3(.034, .042, .027), smoothstep(.72, .88, g.y) * smoothstep(230, 120, h0));
  float snow = smoothstep(95, 170, h0 + 70 * (fbm(p.xz / 45, 5) - .5)) * smoothstep(.50, .74, g.y);
  c = lerp(c, float3(.62, .67, .75), snow);
  if (tree > .2) { n = normalize(float3(height(p.xz - float2(.35, 0), 9, true) - height(p.xz + float2(.35, 0), 9, true), 1.6, height(p.xz - float2(0, .35), 9, true) - height(p.xz + float2(0, .35), 9, true))); c = float3(.016, .028, .018) * (.6 + tree * .10); }
  else c = lerp(c, float3(.016, .026, .018), w * (t > 1500 ? .9 : .55));
  float s = shade(p + float3(0, 1.5 + tree, 0)); float dif = saturate(dot(n, sun));
  float3 r = c * (light * dif * s * 1.5 + amb * (.6 + .4 * n.y) + light * .05 * saturate(dot(n, normalize(float3(-sun.x, .1, -sun.z)))));
  return fog(r, o, d, t);
}

// Trees close to the viewer: flat shapes on two layers of their own, so they slide over the scene.
float slope(float x, float frame) { return span > 0 ? -.40 * smoothstep(-frame + .02, -frame - .30, x) : 0; } // the hillside falls away towards the portrait screen
float conifer(float2 q, float spacing, float tall, float k, float frame) {
  float hit = q.y < slope(q.x, frame) - tall * .10 + tall * .22 * smoothstep(.3, 1, abs(q.x) / frame) + (noised(float2(q.x * 60, k)).x - .5) * tall * .05; float at = floor(q.x / spacing);
  [loop] for (int i = -4; i <= 4; i++) {
    float id = at + i, r = hash(float2(id, k)), r2 = hash(float2(id, k + 9)); float x0 = (id + .5 + (r - .5) * .9) * spacing;
    float edge = smoothstep(.25, 1, abs(x0) / frame); float h = tall * (.45 + .65 * r2) * (.42 + 1.05 * edge); float base = -tall * (.22 - .30 * edge) + (noised(float2(x0 * 7, k)).x - .5) * tall * .18 + slope(x0, frame);
    float t = (q.y - base) / h; if (t < 0 || t > 1) continue;
    float dx = q.x - x0 - .010 * h * sin(t * 5 + r * 9); float side = dx < 0 ? 1 : 2; dx = abs(dx);
    float tiers = 11 + floor(7 * r), y = t * tiers + side * .37 + r * 3, s = frac(y), n = hash(float2(floor(y) + side * 50, id + k));
    float reach = pow(1 - t, .82) * (.15 + .05 * r2) * h * (.62 + .5 * n);
    float w = reach * lerp(1, .30, pow(s, .7)); // widest at the bottom of each branch, drooping tip
    w *= .74 + .30 * noised(float2(t * 150, id * 7 + side * 31)).x + .16 * noised(float2(t * 420, id * 5 + side * 17)).x; // needles
    if (dx < w || dx < .0065 * h * (1.2 - t)) hit = 1;
  }
  return hit;
}

struct Out { float4 color : SV_Target0; float4 depth : SV_Target1; };
Out main(float4 at : SV_Position) {
  setup(); float2 uv = (at.xy + jitter) / size; uv.y = 1 - uv.y;
  float az = (uv.x - .5) * view.x + turn, el = (uv.y - horizon) * view.y; float3 o = float3(0, 26, 150), d = float3(sin(az) * cos(el), sin(el), cos(az) * cos(el)); // curved picture: no stretched sides
  Out r; if (only > 0) { float3 k = sky(d, true); k = lerp(k, fog(k, o, d, 6500), .75 * exp(-max(d.y, 0) * 16)); k *= phase == 0 ? 1.15 : phase == 2 ? .62 : .72; k = k * (2.51 * k + .03) / (k * (2.43 * k + .59) + .14); k = pow(saturate(k), 1 / 2.2) * (1 - .22 * pow(length((uv - .5) * float2(1, .9)) * 1.35, 3)); r.color = float4(k, 1); r.depth = 0; return r; }
  float t = march(o, d, 1, 6500, 1400, true); float3 c; float dist = t;
  float water = d.y < 0 ? -o.y / d.y : -1;
  if (water > 0 && (t < 0 || water < t)) {
    float3 p = o + d * water; float ripple = .010 / (1 + water * .004);
    float3 n = normalize(float3((fbm(p.xz * float2(.10, .42), 5) - .48) * ripple * 3, 1, (fbm(p.xz * float2(.13, .55) + 40, 5) - .48) * ripple * 5));
    float3 f = reflect(d, n); f.y = max(f.y, .002); f = normalize(f);
    float m = march(p + float3(0, .3, 0), f, 2, 5000, 700, true);
    float3 mirror = m > 0 ? land(p, f, m, true) : fog(sky(f, true), p, f, 6500);
    float fr = .05 + .95 * pow(1 - saturate(dot(-d, n)), 4); c = lerp(float3(.006, .012, .017) + amb * .05, mirror, saturate(fr * .92)); c = fog(c, o, d, water); dist = water;
  } else if (t > 0) c = land(o, d, t, true);
  else { c = sky(d, true); c = lerp(c, fog(c, o, d, 6500), .75 * exp(-max(d.y, 0) * 16)); }
  c *= phase == 0 ? 1.15 : phase == 2 ? .62 : .72;
  c = c * (2.51 * c + .03) / (c * (2.43 * c + .59) + .14); c = pow(saturate(c), 1 / 2.2);
  c *= 1 - .22 * pow(length((uv - .5) * float2(1, .9)) * 1.35, 3);
  r.color = float4(c, 1);
  float unit = span > 0 ? 1.10 : view.y / .55; float2 q = float2((uv.x - .5) * view.x + (span > 0 ? turn : 0), uv.y * view.y - (span > 0 ? .4584 : 0)) / unit; float frame = (span > 0 ? 1.01 : .5 * view.x) / unit;
  float nearer = conifer(q - float2(0, .015), .050, .235, 11, frame), middle = conifer(q - float2(.02, .045), .024, .105, 23, frame * 1.15);
  r.depth = float4(dist > 0 ? .65 * sqrt(saturate(110 / dist)) : 0, nearer, middle, 1);
  return r;
}
