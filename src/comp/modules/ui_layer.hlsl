// Shaders of ui_layer.cpp. Built into ui_layer.inc with, one after the other:
//   fxc /nologo /T ps_2_b /E soft_ps /O3 /Vn SOFT_PS /Fh ... ui_layer.hlsl
//   fxc /nologo /T ps_2_b /E sharp_ps /O3 /Vn SHARP_PS /Fh ... ui_layer.hlsl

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

float4 soft_ps(float2 uv : TEXCOORD0) : COLOR
{
	around a = look(uv);
	float4 x = spline(a.f.x), y = spline(a.f.y), sum = 0;
	[unroll] for (int j = 0; j < 4; ++j) {
		sum += y[j] * mul(x, float4x4(a.c[j][0], a.c[j][1], a.c[j][2], a.c[j][3]));
	}
	return out_of(sum);
}

// Weighs the pixels with a bell that is narrow across an edge and long along it, so that the steps in it run together while it
// stays sharp. Where nothing has a direction the bell is round.
static const float ACROSS = 0.34, ROUND = 0.44, ALONG = 1.08;
static const float FAINT = 0.008;            // what counts as an edge: dithering should not

float4 sharp_ps(float2 uv : TEXCOORD0) : COLOR
{
	around a = look(uv);

	// Which way the colours change, as squares and product, from the four pixels next to the point.
	static const float4 HEED = float4(0.5, 0.8, 0.4, 1.2);
	float4 near_by = float4((1.0 - a.f.x) * (1.0 - a.f.y), a.f.x * (1.0 - a.f.y), (1.0 - a.f.x) * a.f.y, a.f.x * a.f.y);
	float3 change = 0;
	[unroll] for (int k = 0; k < 4; ++k)
	{
		int x = 1 + k % 2, y = 1 + k / 2;
		float4 down = a.c[y + 1][x + 1] - a.c[y - 1][x - 1], up = a.c[y - 1][x + 1] - a.c[y + 1][x - 1];
		float4 gx = ((down + up) * 3.0 + (a.c[y][x + 1] - a.c[y][x - 1]) * 10.0) / 32.0;
		float4 gy = ((down - up) * 3.0 + (a.c[y + 1][x] - a.c[y - 1][x]) * 10.0) / 32.0;
		change += near_by[k] * float3(dot(gx * gx, HEED), dot(gy * gy, HEED), dot(gx * gy, HEED));
	}
	float2 twice = float2(change.x - change.y, 2.0 * change.z);      // twice the angle of the change
	float strength = sqrt(dot(twice, twice) + 1e-10);
	twice /= strength;

	float along = lerp(ROUND, ALONG, saturate(strength / (change.x + change.y + FAINT)));
	float across = lerp(ROUND, ACROSS, saturate(strength / (change.x + change.y + FAINT)));
	float2 narrow = 0.5 / float2(across * across, along * along);
	float mean = (narrow.x + narrow.y) * 0.5, skew = (narrow.x - narrow.y) * 0.5;

	float4 sum = 0;
	float total = 0;
	[unroll] for (int j = 0; j < 4; ++j)
	{
		float dy = j - 1 - a.f.y;
		float4 dx = float4(-1, 0, 1, 2) - a.f.x;
		float4 weight = exp(-(mean * (dx * dx + dy * dy) + skew * (twice.x * (dx * dx - dy * dy) + twice.y * 2.0 * dx * dy)));
		float4 rim = max(abs(dx), abs(dy)) * 0.5;
		rim *= rim;
		weight *= saturate(1.0 - rim * rim);                         // so that no pixel comes or goes with a jump
		sum += mul(weight, float4x4(a.c[j][0], a.c[j][1], a.c[j][2], a.c[j][3]));
		total += dot(weight, 1.0);
	}
	return out_of(sum / total);
}
