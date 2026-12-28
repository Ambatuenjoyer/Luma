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

// A rendered scene: the picture and two more with what stands in front taken away, each with real distances (depth.py).
// Where moving uncovers something, the next picture shows what is really there, so nothing is stretched.
Texture2D c0 : register(t0); Texture2D c1 : register(t1); Texture2D c2 : register(t2); Texture2D d0 : register(t3); Texture2D d1 : register(t4); Texture2D d2 : register(t5);
float3 meet(Texture2D t, float2 uv, uniform int N) { // the depth met, and how much of it lies hidden behind an edge
  float a = 0, b = 1; [loop] for (int i = 0; i <= N; i++) { float d = 1 - i / (float)N; if (t.SampleLevel(s, uv + shift * (d - focus), 0).r >= d) { a = d; break; } b = d; }
  if (b > a) [loop] for (int k = 0; k < 6; k++) { float m = (a + b) * .5; if (t.SampleLevel(s, uv + shift * (m - focus), 0).r >= m) a = m; else b = m; }
  // An edge is a ramp one pixel wide here, so look a pixel and a half further along the way to see what stands behind it.
  float2 size; t.GetDimensions(size.x, size.y); float on = min(1.5 / max(length(shift * size), .01), .5);
  return float3(a, smoothstep(.015, .04, t.SampleLevel(s, uv + shift * (a - on - focus), 0).r - a), a + on); // the last: just before the edge
}
float4 scene(float4 at : SV_Position) : SV_Target {
  float2 uv = corner + at.xy * scale; float3 m = meet(d0, uv, 48); float3 c = c0.SampleLevel(s, uv + shift * (m.x - focus), 0).rgb;
  [branch] if (m.y > 0) {
    float3 n = meet(d1, uv, 48); float3 e = c1.SampleLevel(s, uv + shift * (n.x - focus), 0).rgb;
    [branch] if (n.y > 0) { // behind a tree: more forest, then what stands beside the edge will do, or open country
      float2 p = uv + shift * (n.z - focus); float wood = smoothstep(.06, .10, d1.SampleLevel(s, p, 0).r);
      e = lerp(e, lerp(c2.SampleLevel(s, uv + shift * (meet(d2, uv, 24).x - focus), 0).rgb, c1.SampleLevel(s, p, 0).rgb, wood), n.y);
    }
    c = lerp(c, e, m.y);
  }
  return float4(c, 1);
}

// Separate layers, far to near, each moved as a whole: nothing is bent and nothing has to be guessed.
cbuffer L : register(b1) { float4 place[3]; }; // where the screen's corner lies in the layer, and the size of one screen pixel
Texture2D far_ : register(t0); Texture2D mid_ : register(t1); Texture2D near_ : register(t2);
float4 layers(float4 at : SV_Position) : SV_Target {
  float3 c = far_.SampleLevel(s, place[0].xy + at.xy * place[0].zw, 0).rgb;
  float2 p = place[1].xy + at.xy * place[1].zw; if (p.y > 0) { float4 l = mid_.SampleLevel(s, p, 0); c = c * (1 - l.a) + l.rgb; }
  p = place[2].xy + at.xy * place[2].zw; if (p.y > 0) { float4 l = near_.SampleLevel(s, p, 0); c = c * (1 - l.a) + l.rgb; }
  return float4(c + (frac(52.9829189 * frac(dot(at.xy, float2(.06711056, .00583715)))) - .5) / 255, 1);
}
