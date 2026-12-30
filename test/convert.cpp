// Copyright 2026 Hangouts
// SPDX-License-Identifier: GPL-2.0-or-later

// What a share does with a lent picture (PLAYER.md): copies it, then has the graphics card's video processor turn it into
// NV12 for the encoder. `convert.exe <name>` prints the format, then how bright the result is, from 16 (black) to 235.
// Reading its colours isn't enough: the first try of a share with a real game failed right here.
#include <cstdint>
#include <cstdio>
#include <string>

#include <Windows.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

int Failed(const char* what, HRESULT hr)
{
  std::printf("%s failed: %08lx\n", what, static_cast<unsigned long>(hr));
  return 1;
}

int main(int count, char** words)
{
  const std::string name = count > 1 ? words[1] : "";
  const std::wstring base = L"Local\\" + std::wstring(name.begin(), name.end());
  const HANDLE memory = OpenFileMappingW(FILE_MAP_READ, FALSE, base.c_str());
  const auto* const lent = memory ? static_cast<const volatile std::uint32_t*>(MapViewOfFile(memory, FILE_MAP_READ, 0, 0, 20)) : nullptr;
  if (!lent)
    return Failed("opening the memory", HRESULT_FROM_WIN32(GetLastError()));

  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT,
                                 nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context);
  ComPtr<ID3D11Device1> device1;
  ComPtr<ID3D11VideoDevice> video_device;
  ComPtr<ID3D11VideoContext> video;
  if (FAILED(hr) || FAILED(hr = device.As(&device1)) || FAILED(hr = device.As(&video_device)) || FAILED(hr = context.As(&video)))
    return Failed("a device", hr);

  ComPtr<ID3D11Texture2D> theirs, copy, nv12, read;
  ComPtr<IDXGIKeyedMutex> lock;
  if (FAILED(hr = device1->OpenSharedResourceByName((base + L"-" + std::to_wstring(lent[1])).c_str(), DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                                                    IID_PPV_ARGS(&theirs))) ||
      FAILED(hr = theirs.As(&lock)))
    return Failed("opening the picture", hr);
  D3D11_TEXTURE2D_DESC in;
  theirs->GetDesc(&in);
  std::printf("format %d, %u x %u\n", in.Format, in.Width, in.Height);
  in.MiscFlags = 0;
  if (FAILED(hr = device->CreateTexture2D(&in, nullptr, &copy)) || FAILED(hr = lock->AcquireSync(0, 1000)))
    return Failed("copying", hr);
  context->CopyResource(copy.Get(), theirs.Get());
  lock->ReleaseSync(0);

  const UINT width = lent[2] & ~1u, height = lent[3] & ~1u;
  D3D11_TEXTURE2D_DESC out = {width, height, 1, 1, DXGI_FORMAT_NV12, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE};
  ComPtr<ID3D11VideoProcessorEnumerator> kinds;
  ComPtr<ID3D11VideoProcessor> processor;
  ComPtr<ID3D11VideoProcessorInputView> from;
  ComPtr<ID3D11VideoProcessorOutputView> to;
  const D3D11_VIDEO_PROCESSOR_CONTENT_DESC content = {D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE, {60, 1}, in.Width, in.Height, {60, 1}, width, height, D3D11_VIDEO_USAGE_PLAYBACK_NORMAL};
  const D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC from_desc = {0, D3D11_VPIV_DIMENSION_TEXTURE2D};
  const D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC to_desc = {D3D11_VPOV_DIMENSION_TEXTURE2D};
  if (FAILED(hr = device->CreateTexture2D(&out, nullptr, &nv12)) || FAILED(hr = video_device->CreateVideoProcessorEnumerator(&content, &kinds)) ||
      FAILED(hr = video_device->CreateVideoProcessor(kinds.Get(), 0, &processor)))
    return Failed("a processor", hr);
  if (FAILED(hr = video_device->CreateVideoProcessorInputView(copy.Get(), kinds.Get(), &from_desc, &from)))
    return Failed("taking this format", hr);
  if (FAILED(hr = video_device->CreateVideoProcessorOutputView(nv12.Get(), kinds.Get(), &to_desc, &to)))
    return Failed("the result", hr);
  D3D11_VIDEO_PROCESSOR_STREAM stream = {TRUE};
  stream.pInputSurface = from.Get();
  if (FAILED(hr = video->VideoProcessorBlt(processor.Get(), to.Get(), 0, 1, &stream)))
    return Failed("converting", hr);

  out.Usage = D3D11_USAGE_STAGING;
  out.BindFlags = 0;
  out.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  D3D11_MAPPED_SUBRESOURCE at;
  if (FAILED(hr = device->CreateTexture2D(&out, nullptr, &read)))
    return Failed("reading", hr);
  context->CopyResource(read.Get(), nv12.Get());
  if (FAILED(hr = context->Map(read.Get(), 0, D3D11_MAP_READ, 0, &at)))
    return Failed("reading", hr);
  std::uint64_t sum = 0;
  for (UINT y = 0; y < height; ++y)
    for (UINT x = 0; x < width; ++x)
      sum += static_cast<const std::uint8_t*>(at.pData)[y * at.RowPitch + x];
  std::printf("brightness %.1f\n", static_cast<double>(sum) / width / height);
  return 0;
}
