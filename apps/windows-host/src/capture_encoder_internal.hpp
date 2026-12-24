#pragma once

#include "deskmate/windows/capture_encoder.hpp"

#ifdef _WIN32
#include <windows.h>
// d3d10_1.h includes d3d10.h in the SAL-correct order; including d3d10.h
// first trips the Windows SDK guard
// "#error: d3d10.h is included before d3d10_1.h" (MSVC C1189).
#include <d3d10_1.h>
#include <d3d11.h>
#include <d3d11_1.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <mftransform.h>
#include <objbase.h>
#include <strmif.h>  // ICodecAPI (codecapi.h only declares GUIDs)
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

#if defined(__GNUC__) && !defined(_MSC_VER)
__CRT_UUID_DECL(ICodecAPI, 0x901db4c7, 0x31ce, 0x41a2, 0x85, 0xdc, 0x8f, 0xa0,
                0xbf, 0x41, 0xb8, 0xda)
#endif

#ifndef CURSOR_SUPPRESSED
#define CURSOR_SUPPRESSED 0x00000002
#endif

namespace deskmate::windows::capture_detail {

// Define CodecAPI GUIDs locally so both MSVC and llvm-mingw compile/link
// without extra strmiids/uuid dependencies.
inline constexpr GUID kCodecApiCommonRateControlMode = {
    0x1c0608e9,
    0x370c,
    0x4710,
    {0x8a, 0x58, 0xcb, 0x61, 0x81, 0xc4, 0x24, 0x23}};
inline constexpr GUID kCodecApiCommonLowLatency = {
    0x9d3ecd55,
    0x89e8,
    0x490a,
    {0x97, 0x0a, 0x0c, 0x95, 0x48, 0xd5, 0xa5, 0x6e}};
inline constexpr GUID kCodecApiVideoForceKeyFrame = {
    0x398c1b98,
    0x8353,
    0x475a,
    {0x9e, 0xf2, 0x8f, 0x26, 0x5d, 0x26, 0x03, 0x45}};
inline constexpr GUID kCodecApiMPVDefaultBPictureCount = {
    0x8d390aac,
    0xdc5c,
    0x4200,
    {0xb5, 0x7f, 0x81, 0x4d, 0x04, 0xba, 0xba, 0xb2}};
inline constexpr GUID kCodecApiMPVGOPSize = {
    0x95f31b26,
    0x95a4,
    0x41aa,
    {0x93, 0x03, 0x24, 0x6a, 0x7f, 0xc6, 0xee, 0xf1}};
inline constexpr GUID kCodecApiCommonQualityVsSpeed = {
    0x98332df8,
    0x03cd,
    0x476b,
    {0x89, 0xfa, 0x3f, 0x9e, 0x44, 0x2d, 0xec, 0x9f}};
inline constexpr GUID kCodecApiCommonMeanBitRate = {
    0xf7222374,
    0x2144,
    0x4815,
    {0xb5, 0x50, 0xa3, 0x7f, 0x8e, 0x12, 0xee, 0x52}};
inline constexpr GUID kCodecApiCommonMaxBitRate = {
    0x9651eae4,
    0x39b9,
    0x4ebf,
    {0x85, 0xef, 0xd7, 0xf4, 0x44, 0xec, 0x74, 0x65}};
inline constexpr GUID kCodecApiCommonBufferSize = {
    0x0db96574,
    0xb6a4,
    0x4c8b,
    {0x81, 0x06, 0x37, 0x73, 0xde, 0x03, 0x10, 0xcd}};
inline constexpr GUID kCodecApiCommonRealTime = {
    0x143a0ff6,
    0xa131,
    0x43da,
    {0xb8, 0x1e, 0x98, 0xfb, 0xb8, 0xec, 0x37, 0x8e}};
inline constexpr GUID kCodecApiVideoMaxNumRefFrame = {
    0x964829ed,
    0x94f9,
    0x43b4,
    {0xb7, 0x4d, 0xef, 0x40, 0x94, 0x4b, 0x69, 0xa0}};
inline constexpr GUID kMftFriendlyNameAttr = {
    0x314ffbae,
    0x5b41,
    0x4c95,
    {0x9c, 0x19, 0x4e, 0x7d, 0x58, 0x6f, 0xac, 0xe3}};
inline constexpr GUID kMftEnumHardwareVendorIdAttr = {
    0x3aecb0cc,
    0x035b,
    0x4bcc,
    {0x81, 0x85, 0x2b, 0x8d, 0x55, 0x1e, 0xf3, 0xaf}};
inline constexpr GUID kMftEnumAdapterLuidAttr = {
    0x1d39518c,
    0xe220,
    0x4da8,
    {0xa0, 0x7f, 0xba, 0x17, 0x25, 0x52, 0xd6, 0xb1}};
inline constexpr GUID kMfMtMpeg2Profile = {
    0xad76a80b,
    0x2d5c,
    0x4e0b,
    {0xb3, 0x75, 0x64, 0xe5, 0x20, 0x13, 0x70, 0x36}};
inline constexpr GUID kMfLowLatencyAttr = {
    0x9c27891a,
    0xed7a,
    0x40e1,
    {0x88, 0xe8, 0xb2, 0x27, 0x27, 0xa0, 0x24, 0xee}};
// Local MF constants so MSVC and MinGW/older Windows SDKs compile cleanly.
inline constexpr GUID kMfVideoFormatP010 = {
    0x30313050,
    0x0000,
    0x0010,
    {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
inline constexpr UINT32 kHevcProfileMain10 = 2U;  // eAVEncH265VProfile_Main_420_10
inline constexpr UINT32 kMfVideoPrimariesBt2020 = 9U;
inline constexpr UINT32 kMfVideoPrimariesDciP3 = 11U;
inline constexpr UINT32 kMfVideoTransFunc2084 = 15U;
inline constexpr UINT32 kMfVideoTransferMatrixBt2020_10 = 4U;

bool ensure_media_foundation_started();
bool try_configure_mft_types(
    IMFTransform* encoder, int width, int height, double requested_fps,
    bool hevc, UINT32 bitrate, double& chosen_fps_out, HRESULT& last_out_hr,
    HRESULT& last_in_hr, bool target_display_p3 = false,
    bool* p3_accepted_out = nullptr, bool p010_input = false,
    deskmate::protocol::DynamicRangeMode dynamic_range_mode =
        deskmate::protocol::DynamicRangeMode::Sdr8Bit,
    bool* color_meta_accepted_out = nullptr);
std::string wide_to_utf8(const wchar_t* text);
std::wstring utf8_to_wide(const std::string& text);
std::uint32_t stable_display_id(const std::string& device_name,
                                std::uint32_t fallback);
std::string hex_hr(HRESULT hr);
void disable_thread_power_throttling();
void convert_bgra_to_nv12(const std::uint8_t* src, int src_pitch, int src_w,
                          int src_h, int dst_w, int dst_h,
                          std::vector<std::uint8_t>& dst);
bool is_standard_system_cursor(HCURSOR cursor);
void build_fallback_arrow_premul(std::vector<std::uint32_t>& premul, int size,
                                 float dpi_scale = 1.0F);

}  // namespace deskmate::windows::capture_detail
#endif  // _WIN32
