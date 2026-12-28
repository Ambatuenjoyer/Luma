// Shows a picture with depth from a slightly moved viewpoint. Every point slides by its own depth.
cbuffer C : register(b0) { float2 scale; float2 corner; float2 shift; float focus; float blend; float4 nearer; float4 middle; float hasFront; float skyPart; float2 pad; };
Texture2D now : register(t0); Texture2D next : register(t1); Texture2D depth : register(t2); Texture2D front : register(t3); Texture2D skyNow : register(t4); Texture2D skyNext : register(t5); SamplerState s : register(s0);
float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 1 ? 3 : -1, i == 2 ? -3 : 1, 0, 1); }
float at_(float2 p) { return depth.SampleLevel(s, p, 0).r; }
float4 ps(float4 at : SV_Position) : SV_Target {
  float2 uv = corner + at.xy * scale;
  // Walk from near to far until the picture's surface is met, so near things cover far ones, then close in on it.
  const int N = 20; float d = 0, last = 1; bool met = false;
  [loop] for (int i = 0; i <= N; i++) { d = 1 - i / (float)N * .96; if (at_(uv + shift * (d - focus)) >= d) { met = true; break; } last = d; }
  if (met) { float a = d, b = last; [loop] for (int k = 0; k < 6; k++) { float m = (a + b) * .5; if (at_(uv + shift * (m - focus)) >= m) a = m; else b = m; } d = a; } else d = skyPart > 0 ? .04 : 0;
  float2 p = uv + shift * (d - focus); float3 c = lerp(now.SampleLevel(s, p, 0).rgb, next.SampleLevel(s, p, 0).rgb, blend);
  if (skyPart > 0) { float2 q = uv + shift * (0 - focus); if (q.y < skyPart) { q.y /= skyPart; c = lerp(lerp(skyNow.SampleLevel(s, q, 0).rgb, skyNext.SampleLevel(s, q, 0).rgb, blend), c, smoothstep(.015, .075, at_(p))); } }
  if (hasFront > 0) { c = lerp(c, middle.rgb, front.SampleLevel(s, uv + shift * (.80 - focus), 0).g); c = lerp(c, nearer.rgb, front.SampleLevel(s, uv + shift * (1 - focus), 0).r); }
  return float4(c + (frac(52.9829189 * frac(dot(at.xy, float2(.06711056, .00583715)))) - .5) / 255, 1);
}
