// Shaders of overlay.cpp. Built into overlay.inc with, each appended to the last:
//   fxc /nologo /T vs_2_0 /E mask_vs /O3 /Vn MASK_VS /Fh ... overlay.hlsl
//   fxc /nologo /T ps_2_0 /E mask_ps /O3 /Vn MASK_PS /Fh ... overlay.hlsl
//   fxc /nologo /T ps_2_0 /E button_ps /O3 /Vn BUTTON_PS /Fh ... overlay.hlsl

// A car's outline, from the mesh the scene shows.
float4x4 to_mask : register(c0);
float4 mask_vs(float4 position : POSITION) : POSITION
{
	return mul(float4(position.xyz, 1), to_mask);
}
float4 mask_ps() : COLOR
{
	return 1;
}

// The game's 2D with the path traced car over it.
sampler traced : register(s0);
sampler button : register(s1);      // alpha: whether this pixel is ours to draw
sampler mask : register(s2);
float4 button_ps(float2 at_traced : TEXCOORD0, float2 at_button : TEXCOORD1, float2 at_mask : TEXCOORD2) : COLOR
{
	float4 flat_button = tex2D(button, at_button);
	return float4(lerp(flat_button.rgb, tex2D(traced, at_traced).rgb, tex2D(mask, at_mask).r), flat_button.a);
}
