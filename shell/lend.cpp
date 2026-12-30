// Copyright 2026 Hangouts
// SPDX-License-Identifier: GPL-2.0-or-later

#include "lend.h"

#include <cstdint>
#include <format>
#include <random>
#include <string>

#include <dxgi1_2.h>
#include <wrl/client.h>

#include "shell.h"

using Microsoft::WRL::ComPtr;

namespace
{
// PLAYER.md describes it.
struct Shared
{
  std::uint32_t version, generation, width, height, pictures;
};
volatile Shared* s_shared = nullptr;
std::wstring s_name;
int s_width = 0, s_height = 0;  // to show it at, 0 while the engine hasn't said

ComPtr<ID3D11Texture2D> s_lent;
ComPtr<IDXGIKeyedMutex> s_lock;
HANDLE s_handle = nullptr;  // its name lasts as long as this
std::uint32_t s_generation = 0;  // its number. The shared one follows once a picture is in it

// Dolphin's textures say only how large a pixel is, not what's in it, and the graphics card's converter for a share takes
// none like that. The two can be copied into each other.
DXGI_FORMAT Said(DXGI_FORMAT format)
{
  switch (format)
  {
  case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    return DXGI_FORMAT_R8G8B8A8_UNORM;
  case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    return DXGI_FORMAT_B8G8R8A8_UNORM;
  case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    return DXGI_FORMAT_R10G10B10A2_UNORM;
  case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    return DXGI_FORMAT_R16G16B16A16_FLOAT;
  default:
    return format;
  }
}

bool Make(ID3D11Device* device, DXGI_FORMAT format, UINT width, UINT height)
{
  s_lock.Reset();
  s_lent.Reset();
  if (s_handle)
    CloseHandle(s_handle);
  s_handle = nullptr;
  D3D11_TEXTURE2D_DESC desc = {width, height, 1, 1, format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0,
                               D3D11_RESOURCE_MISC_SHARED_NTHANDLE | D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX};
  ComPtr<IDXGIResource1> resource;
  const std::wstring name = std::format(L"{}-{}", s_name, s_generation + 1);
  if (FAILED(device->CreateTexture2D(&desc, nullptr, &s_lent)) || FAILED(s_lent.As(&s_lock)) || FAILED(s_lent.As(&resource)) ||
      FAILED(resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, name.c_str(), &s_handle)))
  {
    s_lent.Reset();
    return false;
  }
  ++s_generation;
  return true;
}
}  // namespace

namespace Lend
{
void Open()
{
  if (s_shared)
    return;
  // Its own each time. No secret: Windows' default rights keep other accounts out.
  std::random_device any;
  const std::string name = std::format("hangouts-picture-{:08x}{:08x}{:08x}{:08x}", any(), any(), any(), any());
  s_name = L"Local\\" + std::wstring(name.begin(), name.end());
  const HANDLE memory = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Shared), s_name.c_str());
  auto* const shared = memory ? static_cast<volatile Shared*>(MapViewOfFile(memory, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared))) : nullptr;
  if (!shared)
    return;
  shared->version = 1;
  s_shared = shared;
  Shell::Say({{"ev", Shell::Json("lends")}, {"name", Shell::Json(name)}});
}

void Shape(int width, int height)
{
  s_width = width;
  s_height = height;
  // at once: a game that stands still sends no other picture
  if (s_shared)
  {
    s_shared->width = width;
    s_shared->height = height;
  }
}

void Picture(ID3D11Texture2D* texture, const RECT& part)
{
  // Each one, also while nobody reads: a game that stands still or is paused shows no other, and a share may begin then.
  if (!s_shared || part.right <= part.left || part.bottom <= part.top)
    return;

  D3D11_TEXTURE2D_DESC desc, lent = {};
  texture->GetDesc(&desc);
  if (s_lent)
    s_lent->GetDesc(&lent);
  const UINT width = part.right - part.left, height = part.bottom - part.top;
  const DXGI_FORMAT format = Said(desc.Format);
  ComPtr<ID3D11Device> device;
  ComPtr<ID3D11DeviceContext> context;
  texture->GetDevice(&device);
  device->GetImmediateContext(&context);
  if ((lent.Width != width || lent.Height != height || lent.Format != format) && !Make(device.Get(), format, width, height))
    return;
  // The reader holds it for a moment only. Not waiting at all could leave out the last picture before a standstill.
  const HRESULT mine = s_lock->AcquireSync(0, 2);
  if (mine == static_cast<HRESULT>(WAIT_ABANDONED))
  {
    s_lent.Reset();  // its reader died holding it: a new one with the next picture
    return;
  }
  if (mine != S_OK)
    return;
  const D3D11_BOX box = {static_cast<UINT>(part.left), static_cast<UINT>(part.top), 0, static_cast<UINT>(part.right), static_cast<UINT>(part.bottom), 1};
  context->CopySubresourceRegion(s_lent.Get(), 0, 0, 0, 0, texture, 0, &box);
  s_lock->ReleaseSync(0);
  s_shared->width = s_width ? s_width : width;
  s_shared->height = s_height ? s_height : height;
  s_shared->generation = s_generation;
  s_shared->pictures = s_shared->pictures + 1;
}
}  // namespace Lend
