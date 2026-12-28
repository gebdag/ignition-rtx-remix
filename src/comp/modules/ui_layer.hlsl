// The HUD filter of ui_layer.cpp. Built into ui_layer.inc with:
//   fxc /nologo /T ps_2_b /E filter_ps /O3 /Vn FILTER_PS /Fh ui_layer.inc ui_layer.hlsl

// The game's frame buffer. Pixels it did not draw have no alpha, and a colour that must not show.
sampler picture : register(s0);
float4 size : register(c0);          // in pixels, and one over that

// The 4 by 4 pixels around a point, with the colour already multiplied by alpha, so that what is not there adds nothing.
struct around { float4 c[4][4]; float2 f; };

around look(float2 uv)
{
	around a;
	float2 p = uv * size.xy - 0.5;
	float2 i = floor(p);
	a.f = p - i;
	[unroll] for (int y = 0; y < 4; ++y) {
		[unroll] for (int x = 0; x < 4; ++x) {
			float4 c = tex2D(picture, clamp(i + float2(x, y) - 0.5, 0.5, size.xy - 0.5) * size.zw);
			a.c[y][x] = float4(c.rgb * c.a, c.a);
		}
	}
	return a;
}

// The device multiplies by alpha itself.
float4 out_of(float4 c)
{
	return float4(c.rgb / max(c.a, 1.0 / 255.0), c.a);
}

float4 spline(float f)
{
	float g = 1.0 - f;
	return float4(g * g * g, (3.0 * f - 6.0) * f * f + 4.0, (3.0 * g - 6.0) * g * g + 4.0, f * f * f) / 6.0;
}

float4 filter_ps(float2 uv : TEXCOORD0) : COLOR
{
	around a = look(uv);
	float4 x = spline(a.f.x), y = spline(a.f.y), sum = 0;
	[unroll] for (int j = 0; j < 4; ++j) {
		sum += y[j] * mul(x, float4x4(a.c[j][0], a.c[j][1], a.c[j][2], a.c[j][3]));
	}
	return out_of(sum);
}
