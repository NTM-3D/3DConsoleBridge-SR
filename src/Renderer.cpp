#include "Renderer.h"
#include <d3dcompiler.h>
#include <iostream>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "dxgi.lib")

// ── LeiaSR SDK ──────────────────────────────────────────────────────────────
#include "sr/utility/exception.h"
#include "sr/sense/core/inputstream.h"
#include "sr/sense/system/systemsense.h"
#include "sr/world/display/display.h"
#include "sr/weaver/dx11weaver.h"

// ── SR system event listener ─────────────────────────────────────────────────
// Defined here so it doesn't pollute App.h / Renderer.h with SR headers.
class SREventListenerImpl : public SR::SystemEventListener
{
public:
    SR::InputStream<SR::SystemEventStream> stream;
    std::atomic<bool> *m_flag;

    explicit SREventListenerImpl(std::atomic<bool> *flag) : m_flag(flag) {}

    void accept(const SR::SystemEvent &event) override
    {
        switch (event.eventType)
        {
        case SR_eventType::ContextInvalid:
            std::cout << "[SR] ContextInvalid — scheduling recreation" << std::endl;
            *m_flag = true;
            break;
        case SR_eventType::LensOn:
            std::cout << "[SR] Lens ON" << std::endl; break;
        case SR_eventType::LensOff:
            std::cout << "[SR] Lens OFF" << std::endl; break;
        case SR_eventType::UserFound:
            std::cout << "[SR] User found" << std::endl; break;
        case SR_eventType::UserLost:
            std::cout << "[SR] User lost" << std::endl; break;
        default: break;
        }
    }
};

// ── Shader code ──────────────────────────────────────────────────────────────
// The stereo-split shader is unchanged from the AR version.
// It reads a capture-card frame and outputs an SBS image into the view texture.
// OverlayTexWidth/OverlayTexHeight are passed via constant buffer so the
// overlay compositing is correct regardless of per-eye resolution.

__declspec(align(16)) struct StereoConfig {
    int   InputMode;
    int   InputHalfFull;
    int   Bypass;
    int   ShowOverlay;
    int   FPTopEyeLines;
    int   FPBottomEyeLines;
    float FullBarSize;
    float FPEyeAlign;
    float OverlayParallax;
    float OverlayTexWidth;   // width  of the overlay texture in pixels
    float OverlayTexHeight;  // height of the overlay texture in pixels
    float _pad;
};

static const char *g_ShaderCode = R"(
Texture2D InputTexture   : register(t0);
Texture2D OverlayTexture : register(t1);
SamplerState Sampler      : register(s0);
SamplerState SamplerPoint : register(s1);

cbuffer StereoConfig : register(b1) {
    int   InputMode;
    int   InputHalfFull;
    int   Bypass;
    int   ShowOverlay;
    int   FPTopEyeLines;
    int   FPBottomEyeLines;
    float FullBarSize;
    float FPEyeAlign;
    float OverlayParallax;
    float OverlayTexWidth;
    float OverlayTexHeight;
    float _pad;
}

struct VSInput { uint vertexID : SV_VertexID; };
struct PSInput { float4 position : SV_Position; float2 uv : TEXCOORD0; };

PSInput VSMain(VSInput input) {
    PSInput output;
    output.uv = float2((input.vertexID << 1) & 2, input.vertexID & 2);
    output.position = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}

float4 PSMain(PSInput input) : SV_Target {
    float2 uv     = input.uv;
    bool   isLeft = uv.x < 0.5f;
    float2 eyeUV  = uv;
    eyeUV.x = isLeft ? (uv.x * 2.0f) : ((uv.x - 0.5f) * 2.0f);

    float2 sampleUV;
    if (Bypass != 0) {
        sampleUV = eyeUV;
    } else if (InputMode == 0) { // Frame Packing
        float width, totalLines;
        InputTexture.GetDimensions(width, totalLines);
        float topLines    = clamp(float(FPTopEyeLines),    1.0f, totalLines - 1.0f);
        float bottomLines = clamp(float(FPBottomEyeLines), 1.0f, totalLines - 1.0f);
        float bottomStart = totalLines - bottomLines;
        float sharedUsable = max(1.0f, min(topLines, bottomLines));
        float span = max(1.0f, sharedUsable - 1.0f);
        float leftLine     = eyeUV.y * span;
        float rightLineBase = bottomStart;
        float rightLine    = rightLineBase + FPEyeAlign + eyeUV.y * span;
        rightLine = clamp(rightLine, rightLineBase, totalLines - 1.0f);
        sampleUV.x = eyeUV.x;
        sampleUV.y = isLeft ? ((leftLine  + 0.5f) / totalLines)
                            : ((rightLine + 0.5f) / totalLines);
    } else if (InputMode == 1) { // Half SBS
        float srcY = (InputHalfFull != 0)
            ? (eyeUV.y * (1.0f - 2.0f * FullBarSize) + FullBarSize)
            : eyeUV.y;
        sampleUV.x = isLeft ? (eyeUV.x * 0.5f) : (eyeUV.x * 0.5f + 0.5f);
        sampleUV.y = srcY;
    } else if (InputMode == 2) { // Half TAB
        float srcX = (InputHalfFull != 0)
            ? (eyeUV.x * (1.0f - 2.0f * FullBarSize) + FullBarSize)
            : eyeUV.x;
        sampleUV.x = srcX;
        sampleUV.y = isLeft ? (eyeUV.y * 0.5f) : (eyeUV.y * 0.5f + 0.5f);
    } else {
        sampleUV = eyeUV;
    }

    float4 color = InputTexture.Sample(Sampler, sampleUV);

    if (ShowOverlay != 0) {
        // Pixel-perfect overlay composite using parameterised overlay dimensions.
        float eyePX = floor(eyeUV.x * OverlayTexWidth);
        float eyePY = floor(eyeUV.y * OverlayTexHeight);
        float2 quantUV = float2((eyePX + 0.5f) / OverlayTexWidth,
                                (eyePY + 0.5f) / OverlayTexHeight);
        float4 overlay = OverlayTexture.Sample(SamplerPoint, quantUV);
        color.rgb = lerp(color.rgb, overlay.rgb, overlay.a);
    }

    return color;
}
)";

static const char *g_PassthroughShaderCode = R"(
Texture2D SourceTexture : register(t0);
Texture2D OverlayTexture : register(t1);
SamplerState Sampler : register(s0);
SamplerState SamplerPoint : register(s1);

cbuffer StereoConfig : register(b1) {
    int   InputMode;
    int   InputHalfFull;
    int   Bypass;
    int   ShowOverlay;
    int   FPTopEyeLines;
    int   FPBottomEyeLines;
    float FullBarSize;
    float FPEyeAlign;
    float OverlayParallax;
    float OverlayTexWidth;
    float OverlayTexHeight;
    float _pad;
}

struct VSInput { uint vertexID : SV_VertexID; };
struct PSInput { float4 position : SV_Position; float2 uv : TEXCOORD0; };

PSInput VSMain(VSInput input) {
    PSInput output;
    output.uv = float2((input.vertexID << 1) & 2, input.vertexID & 2);
    output.position = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
    return output;
}

float4 PSMain(PSInput input) : SV_Target {
    float4 color = SourceTexture.Sample(Sampler, input.uv);
    if (ShowOverlay != 0) {
        float px = floor(input.uv.x * OverlayTexWidth);
        float py = floor(input.uv.y * OverlayTexHeight);
        float2 quantUV = float2((px + 0.5f) / OverlayTexWidth,
                                (py + 0.5f) / OverlayTexHeight);
        float4 overlay = OverlayTexture.Sample(SamplerPoint, quantUV);
        color.rgb = lerp(color.rgb, overlay.rgb, overlay.a);
    }
    return color;
}
)";

// ── Renderer implementation ───────────────────────────────────────────────────

Renderer::Renderer() {}

Renderer::~Renderer()
{
    DestroyOutputSwapChain();
    ShutdownSR();
}

// ─────────────────────────────────────────────────────────────────────────────
// Phase 1: D3D11 device, settings swap-chain, shaders, constant buffer, samplers
// ─────────────────────────────────────────────────────────────────────────────
bool Renderer::Initialize(HWND hwndSettings)
{
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwndSettings;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    // D3D11_CREATE_DEVICE_VIDEO_SUPPORT is required for Media Foundation
    // hardware decoding on the same device.
    UINT createDeviceFlags = D3D11_CREATE_DEVICE_VIDEO_SUPPORT
                           | D3D11_CREATE_DEVICE_BGRA_SUPPORT;

    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0,
                                                     D3D_FEATURE_LEVEL_10_0 };

    ComPtr<IDXGISwapChain> swapChain;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags,
        featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &swapChain,
        &m_device, &featureLevel, &m_context);

    if (FAILED(hr))
        return false;

    swapChain.As(&m_swapChainSettings);

    // Enable multi-thread protection because Media Foundation callbacks happen
    // on a worker thread.
    ComPtr<ID3D10Multithread> multithread;
    if (SUCCEEDED(m_context.As(&multithread)))
        multithread->SetMultithreadProtected(TRUE);
    else if (SUCCEEDED(m_device.As(&multithread)))
        multithread->SetMultithreadProtected(TRUE);

    ComPtr<ID3D11Texture2D> pBackBuffer;
    m_swapChainSettings->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));
    m_device->CreateRenderTargetView(pBackBuffer.Get(), nullptr, &m_rtvSettings);

    if (!CompileShaders())
        return false;

    // Constant buffer for the stereo-split shader (bound to register b1)
    D3D11_BUFFER_DESC cbDesc = {};
    cbDesc.Usage          = D3D11_USAGE_DYNAMIC;
    cbDesc.ByteWidth      = sizeof(StereoConfig);
    cbDesc.BindFlags      = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    m_device->CreateBuffer(&cbDesc, nullptr, &m_cbStereo);

    // Bilinear sampler for the video frame
    D3D11_SAMPLER_DESC sampDesc = {};
    sampDesc.Filter   = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    m_device->CreateSamplerState(&sampDesc, &m_sampler);

    // Point sampler for the pixel-perfect overlay
    sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    m_device->CreateSamplerState(&sampDesc, &m_pointSampler);

    return true;
}

bool Renderer::CompileShaders()
{
    ComPtr<ID3DBlob> vsBlob, psBlob, passthroughPsBlob, errorBlob;

    HRESULT hr = D3DCompile(g_ShaderCode, strlen(g_ShaderCode),
                            "Shader", nullptr, nullptr,
                            "VSMain", "vs_5_0", 0, 0, &vsBlob, &errorBlob);
    if (FAILED(hr)) {
        if (errorBlob)
            OutputDebugStringA((char *)errorBlob->GetBufferPointer());
        return false;
    }
    m_device->CreateVertexShader(vsBlob->GetBufferPointer(),
                                 vsBlob->GetBufferSize(), nullptr, &m_fullscreenVS);

    hr = D3DCompile(g_ShaderCode, strlen(g_ShaderCode),
                    "Shader", nullptr, nullptr,
                    "PSMain", "ps_5_0", 0, 0, &psBlob, &errorBlob);
    if (FAILED(hr)) {
        if (errorBlob)
            OutputDebugStringA((char *)errorBlob->GetBufferPointer());
        return false;
    }
    m_device->CreatePixelShader(psBlob->GetBufferPointer(),
                                psBlob->GetBufferSize(), nullptr, &m_stereoPS);

    hr = D3DCompile(g_PassthroughShaderCode, strlen(g_PassthroughShaderCode),
                    "PassthroughShader", nullptr, nullptr,
                    "PSMain", "ps_5_0", 0, 0, &passthroughPsBlob, &errorBlob);
    if (FAILED(hr)) {
        if (errorBlob)
            OutputDebugStringA((char *)errorBlob->GetBufferPointer());
        return false;
    }
    m_device->CreatePixelShader(passthroughPsBlob->GetBufferPointer(),
                                passthroughPsBlob->GetBufferSize(), nullptr, &m_passthroughPS);

    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// Phase 2: SR context + view texture + event listener
// (Weaver is deferred until we have an output HWND.)
// ─────────────────────────────────────────────────────────────────────────────
bool Renderer::InitializeSR()
{
    std::lock_guard<std::recursive_mutex> lock(m_srMutex);

    if (m_srContext != nullptr)
        return true;

    // 1. Create SR context (with retry loop matching the weave example)
    if (!CreateSRContextInternal(10.0))
        return false;

    // 2. Get per-view recommended dimensions from the SR display
    SR::Display *display = SR::Display::create(*m_srContext);
    if (!display) return false;

    m_viewTextureWidth  = display->getRecommendedViewsTextureWidth();
    m_viewTextureHeight = display->getRecommendedViewsTextureHeight();

    // 3. Create system-event listener (the weave example pattern)
    SR::SystemSense *systemSense = SR::SystemSense::create(*m_srContext);
    m_srEventListener = new SREventListenerImpl(&m_needsContextRecreation);
    m_srEventListener->stream.set(
        systemSense->openSystemEventStream(m_srEventListener));

    // 4. Create the SBS view texture (input to the weaver)
    if (!CreateViewTexture())
        return false;

    // Weaver + srContext->initialize() happen in CreateWeaverForWindow()
    // once the output HWND is available.
    return true;
}

// Internal: retries SR context creation until the display is ready or timeout
bool Renderer::CreateSRContextInternal(double maxTimeSeconds)
{
    const double startTime = (double)GetTickCount64() / 1000.0;

    while (m_srContext == nullptr)
    {
        try {
            m_srContext = SR::SRContext::create();
            break;
        } catch (SR::ServerNotAvailableException &) {
            // Service is still starting; keep waiting
        }

        Sleep(100);

        double curTime = (double)GetTickCount64() / 1000.0;
        if ((curTime - startTime) > maxTimeSeconds)
            break;
    }

    if (m_srContext == nullptr)
        return false;

    // Wait for the display to report a valid (non-zero) resolution
    bool displayReady = false;
    while (!displayReady)
    {
        SR::Display *display = SR::Display::create(*m_srContext);
        if (display)
        {
            SR_recti loc = display->getLocation();
            if ((loc.right - loc.left) != 0 && (loc.bottom - loc.top) != 0)
            {
                displayReady = true;
                break;
            }
        }

        Sleep(100);

        double curTime = (double)GetTickCount64() / 1000.0;
        if ((curTime - startTime) > maxTimeSeconds)
            break;
    }

    return displayReady;
}

// Create the SBS view texture that the weaver samples from.
// Total size: (m_viewTextureWidth * 2) × m_viewTextureHeight
// Left half = left eye, right half = right eye.
bool Renderer::CreateViewTexture()
{
    m_viewTexture.Reset();
    m_viewTextureSRV.Reset();
    m_viewTextureRTV.Reset();

    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width            = m_viewTextureWidth * 2;
    desc.Height           = m_viewTextureHeight;
    desc.MipLevels        = 1;
    desc.ArraySize        = 1;
    desc.Format           = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage            = D3D11_USAGE_DEFAULT;
    desc.BindFlags        = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;

    if (FAILED(m_device->CreateTexture2D(&desc, nullptr, &m_viewTexture)))
        return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
    srvDesc.Format                    = desc.Format;
    srvDesc.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MostDetailedMip = 0;
    srvDesc.Texture2D.MipLevels       = 1;
    if (FAILED(m_device->CreateShaderResourceView(m_viewTexture.Get(), &srvDesc, &m_viewTextureSRV)))
        return false;

    D3D11_RENDER_TARGET_VIEW_DESC rtvDesc = {};
    rtvDesc.Format             = desc.Format;
    rtvDesc.ViewDimension      = D3D11_RTV_DIMENSION_TEXTURE2D;
    rtvDesc.Texture2D.MipSlice = 0;
    if (FAILED(m_device->CreateRenderTargetView(m_viewTexture.Get(), &rtvDesc, &m_viewTextureRTV)))
        return false;

    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// Create weaver for the given output HWND, then initialize the SR context.
// Must be called after CreateViewTexture() has succeeded.
// ─────────────────────────────────────────────────────────────────────────────
bool Renderer::CreateWeaverForWindow(HWND hwndOutput)
{
    std::lock_guard<std::recursive_mutex> lock(m_srMutex);

    m_hwndOutput = hwndOutput;

    // Create the weaver (non-deprecated path, matching weave-example)
    WeaverErrorCode result = SR::CreateDX11Weaver(
        m_srContext, m_context.Get(), hwndOutput, &m_srWeaver);
    if (result != WeaverErrorCode::WeaverSuccess)
    {
        std::cout << "[SR] CreateDX11Weaver failed with code "
                  << (int)result << std::endl;
        return false;
    }

    // Tell the weaver about our SBS view texture.
    // m_viewTextureWidth is the PER-VIEW width (half of total SBS texture width).
    m_srWeaver->setInputViewTexture(
        m_viewTextureSRV.Get(),
        m_viewTextureWidth,
        m_viewTextureHeight,
        DXGI_FORMAT_R8G8B8A8_UNORM);

        // Initialize the SR context — must come AFTER the weaver is set up.
        // Guard against calling initialize() more than once on the same context
        // (e.g. user Stop → Start without a full context recreation).
        if (!m_srContextInitialized)
        {
            m_srContext->initialize();
            m_srContextInitialized = true;
        }

    return true;
}

void Renderer::DestroyWeaver()
{
    std::lock_guard<std::recursive_mutex> lock(m_srMutex);
    if (m_srWeaver)
    {
        m_srWeaver->destroy();
        m_srWeaver = nullptr;
    }
}

void Renderer::ShutdownSR()
{
    std::lock_guard<std::recursive_mutex> lock(m_srMutex);

    if (m_srWeaver) {
        m_srWeaver->destroy();
        m_srWeaver = nullptr;
    }
    if (m_srEventListener) {
        delete m_srEventListener;
        m_srEventListener = nullptr;
    }
    if (m_srContext) {
        SR::SRContext::deleteSRContext(m_srContext);
        m_srContext = nullptr;
    }

    m_srContextInitialized = false;

    m_viewTexture.Reset();
    m_viewTextureSRV.Reset();
    m_viewTextureRTV.Reset();
}

// Full SR teardown + rebuild (keeps D3D state and output swap chain intact).
bool Renderer::RecreateContext()
{
    std::lock_guard<std::recursive_mutex> lock(m_srMutex);

    m_needsContextRecreation = false;
    m_srContextInitialized   = false;  // fresh context will need initialize()

    // 1. Destroy old SR objects in the correct order
    if (m_srWeaver) { m_srWeaver->destroy(); m_srWeaver = nullptr; }
    if (m_srEventListener) { delete m_srEventListener; m_srEventListener = nullptr; }
    if (m_srContext) { SR::SRContext::deleteSRContext(m_srContext); m_srContext = nullptr; }

    // 2. Re-create SR context (allow more time on recovery)
    if (!CreateSRContextInternal(30.0))
        return false;

    // 3. Re-create event listener
    SR::SystemSense *systemSense = SR::SystemSense::create(*m_srContext);
    m_srEventListener = new SREventListenerImpl(&m_needsContextRecreation);
    m_srEventListener->stream.set(
        systemSense->openSystemEventStream(m_srEventListener));

    // 4. Re-create weaver (view texture is still valid)
    if (m_hwndOutput)
    {
        if (!CreateWeaverForWindow(m_hwndOutput))
            return false;
    }

    return true;
}

// Returns the SR display rectangle; available after InitializeSR().
bool Renderer::GetSRDisplayRect(RECT &outRect)
{
    std::lock_guard<std::recursive_mutex> lock(m_srMutex);
    if (!m_srContext) return false;

    SR::Display *display = SR::Display::create(*m_srContext);
    if (!display) return false;

    SR_recti loc = display->getLocation();
    outRect.left   = (LONG)loc.left;
    outRect.top    = (LONG)loc.top;
    outRect.right  = (LONG)loc.right;
    outRect.bottom = (LONG)loc.bottom;
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// Output swap chain (sized to the SR display, not a fixed 3840×1080)
// ─────────────────────────────────────────────────────────────────────────────
bool Renderer::CreateOutputSwapChain(HWND hwndOutput)
{
    DestroyOutputSwapChain();

    // Derive dimensions from the output window client area.
    // App::StartCapture() already sized the window to the SR display rect.
    RECT clientRect = {};
    GetClientRect(hwndOutput, &clientRect);
    m_outputWidth  = (UINT)(clientRect.right  - clientRect.left);
    m_outputHeight = (UINT)(clientRect.bottom - clientRect.top);

    if (m_outputWidth == 0 || m_outputHeight == 0)
        return false;

    // Obtain DXGI factory from the D3D device
    ComPtr<IDXGIDevice>  dxgiDevice;
    ComPtr<IDXGIAdapter> dxgiAdapter;
    m_device.As(&dxgiDevice);
    dxgiDevice->GetAdapter(&dxgiAdapter);

        // Use the IDXGIFactory1 / DXGI_SWAP_EFFECT_DISCARD path (one buffer) to
        // match the weave-example's swap model: the weaver writes directly into the
        // backbuffer each frame before Present.
    ComPtr<IDXGIFactory1> dxgiFactory1;
    dxgiAdapter->GetParent(IID_PPV_ARGS(&dxgiFactory1));

    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount              = 1;
    sd.BufferDesc.Width         = m_outputWidth;
    sd.BufferDesc.Height        = m_outputHeight;
    sd.BufferDesc.Format        = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate   = { 0, 0 };
    sd.BufferUsage              = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow             = hwndOutput;
    sd.SampleDesc.Count         = 1;
    sd.SampleDesc.Quality       = 0;
    sd.Windowed                 = TRUE;
    sd.SwapEffect               = DXGI_SWAP_EFFECT_DISCARD;

    ComPtr<IDXGISwapChain> swapChain;
    HRESULT hr = dxgiFactory1->CreateSwapChain(m_device.Get(), &sd, &swapChain);
    if (FAILED(hr))
        return false;

    // Block Alt-Enter from changing the swap chain
    dxgiFactory1->MakeWindowAssociation(hwndOutput, DXGI_MWA_NO_WINDOW_CHANGES);

    swapChain.As(&m_swapChainOutput);

    ComPtr<ID3D11Texture2D> pBackBuffer;
    m_swapChainOutput->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));
    m_device->CreateRenderTargetView(pBackBuffer.Get(), nullptr, &m_rtvOutput);

    // Create the weaver now that we have the output HWND
    return CreateWeaverForWindow(hwndOutput);
}

void Renderer::DestroyOutputSwapChain()
{
    DestroyWeaver();
    m_hwndOutput = nullptr;
    m_rtvOutput.Reset();
    m_swapChainOutput.Reset();
}

// ─────────────────────────────────────────────────────────────────────────────
// Settings window frame helpers
// ─────────────────────────────────────────────────────────────────────────────
void Renderer::BeginSettingsFrame()
{
    float clearColor[4] = { 0.15f, 0.15f, 0.15f, 1.0f };
    m_context->ClearRenderTargetView(m_rtvSettings.Get(), clearColor);
    ID3D11RenderTargetView *rtv = m_rtvSettings.Get();
    m_context->OMSetRenderTargets(1, &rtv, nullptr);
}

void Renderer::EndSettingsFrame()
{
    m_swapChainSettings->Present(1, 0);
}

// ─────────────────────────────────────────────────────────────────────────────
// Main per-frame render:
//   Stage A — stereo-split shader → view texture (SBS)
//   Stage B — SR weave() → output swap chain back-buffer
//   Stage C — Present
// ─────────────────────────────────────────────────────────────────────────────
bool Renderer::RenderOutputFrame(
    ComPtr<ID3D11ShaderResourceView> inputTexture,
    ComPtr<ID3D11ShaderResourceView> overlayTexture,
    InputStereoMode mode, int inputHalfFull,
    float fullBarSize, int fpTopEyeLines, int fpBottomEyeLines,
    float fpEyeAlign,
    bool bypass, bool showOverlay, bool weaveEnabled, float parallax,
    double *outPresentBlockMs)
{
    if (!m_rtvOutput || !m_swapChainOutput)
        return false;

    if (weaveEnabled) {
        std::lock_guard<std::recursive_mutex> lock(m_srMutex);
        if (!m_srWeaver)
            return false;
    }

    // ── Stage A: render stereo-split shader into the SBS view texture ─────────
    if (weaveEnabled) {
        // Clean pipeline state (avoid ImGui residue)
        m_context->RSSetScissorRects(0, nullptr);
        m_context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        m_context->OMSetDepthStencilState(nullptr, 0);
        m_context->IASetInputLayout(nullptr);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        // Render to view texture
        float clearColor[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        m_context->ClearRenderTargetView(m_viewTextureRTV.Get(), clearColor);
        ID3D11RenderTargetView *rtv = m_viewTextureRTV.Get();
        m_context->OMSetRenderTargets(1, &rtv, nullptr);

        // Viewport covers the entire SBS view texture
        D3D11_VIEWPORT vp = { 0.0f, 0.0f,
                              (FLOAT)(m_viewTextureWidth * 2),
                              (FLOAT)m_viewTextureHeight,
                              0.0f, 1.0f };
        m_context->RSSetViewports(1, &vp);

        if (inputTexture)
        {
            // Update constant buffer
            D3D11_MAPPED_SUBRESOURCE mapped = {};
            if (SUCCEEDED(m_context->Map(m_cbStereo.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            {
                StereoConfig *cfg = (StereoConfig *)mapped.pData;
                cfg->InputMode       = (int)mode;
                cfg->InputHalfFull   = inputHalfFull;
                cfg->Bypass          = bypass ? 1 : 0;
                cfg->ShowOverlay     = showOverlay ? 1 : 0;
                cfg->FPTopEyeLines   = fpTopEyeLines;
                cfg->FPBottomEyeLines = fpBottomEyeLines;
                cfg->FullBarSize     = fullBarSize;
                cfg->FPEyeAlign      = fpEyeAlign;
                cfg->OverlayParallax = parallax;
                cfg->OverlayTexWidth  = 1920.0f;
                cfg->OverlayTexHeight = 1080.0f;
                cfg->_pad            = 0.0f;
                m_context->Unmap(m_cbStereo.Get(), 0);
            }

            // Bind pipeline
            m_context->VSSetShader(m_fullscreenVS.Get(), nullptr, 0);
            m_context->PSSetShader(m_stereoPS.Get(),     nullptr, 0);

            ID3D11Buffer *cbs[] = { m_cbStereo.Get() };
            m_context->PSSetConstantBuffers(1, 1, cbs);

            ID3D11ShaderResourceView *srvs[] = { inputTexture.Get(),
                                                 overlayTexture.Get() };
            m_context->PSSetShaderResources(0, 2, srvs);

            ID3D11SamplerState *samplers[] = { m_sampler.Get(),
                                               m_pointSampler.Get() };
            m_context->PSSetSamplers(0, 2, samplers);

            m_context->Draw(3, 0);

            // Unbind SRVs so the view texture can be read by the weaver
            ID3D11ShaderResourceView *nullSRVs[2] = { nullptr, nullptr };
            m_context->PSSetShaderResources(0, 2, nullSRVs);
        }

        // Unbind view texture RTV so the weaver can sample from it
        ID3D11RenderTargetView *nullRTV = nullptr;
        m_context->OMSetRenderTargets(1, &nullRTV, nullptr);
    }

    // ── Stage B: weave into the output back-buffer ────────────────────────────
    {
        // Bind the output swap chain's back-buffer as render target; the
        // weaver writes into it during weave().
        float clearColor[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        m_context->ClearRenderTargetView(m_rtvOutput.Get(), clearColor);
        ID3D11RenderTargetView *rtv = m_rtvOutput.Get();
        m_context->OMSetRenderTargets(1, &rtv, nullptr);

        D3D11_VIEWPORT vp = { 0.0f, 0.0f,
                              (FLOAT)m_outputWidth,
                              (FLOAT)m_outputHeight,
                              0.0f, 1.0f };
        m_context->RSSetViewports(1, &vp);

        if (weaveEnabled) {
            std::lock_guard<std::recursive_mutex> lock(m_srMutex);
            if (m_srWeaver)
                m_srWeaver->weave();
        } else if (inputTexture) {
            // Weave disabled: show the unaltered capture input directly.
            D3D11_MAPPED_SUBRESOURCE mapped = {};
            if (SUCCEEDED(m_context->Map(m_cbStereo.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            {
                StereoConfig *cfg = (StereoConfig *)mapped.pData;
                cfg->InputMode = 0;
                cfg->InputHalfFull = 0;
                cfg->Bypass = 1;
                cfg->ShowOverlay = showOverlay ? 1 : 0;
                cfg->FPTopEyeLines = 0;
                cfg->FPBottomEyeLines = 0;
                cfg->FullBarSize = 0.0f;
                cfg->FPEyeAlign = 0.0f;
                cfg->OverlayParallax = 0.0f;
                cfg->OverlayTexWidth = 1920.0f;
                cfg->OverlayTexHeight = 1080.0f;
                cfg->_pad = 0.0f;
                m_context->Unmap(m_cbStereo.Get(), 0);
            }

            m_context->VSSetShader(m_fullscreenVS.Get(), nullptr, 0);
            m_context->PSSetShader(m_passthroughPS.Get(), nullptr, 0);

            ID3D11Buffer *cbs[] = { m_cbStereo.Get() };
            m_context->PSSetConstantBuffers(1, 1, cbs);

            ID3D11ShaderResourceView *srvs[] = { inputTexture.Get(), overlayTexture.Get() };
            m_context->PSSetShaderResources(0, 2, srvs);

            ID3D11SamplerState *samplers[] = { m_sampler.Get(), m_pointSampler.Get() };
            m_context->PSSetSamplers(0, 2, samplers);
            m_context->Draw(3, 0);

            ID3D11ShaderResourceView *nullSRVs[] = { nullptr, nullptr };
            m_context->PSSetShaderResources(0, 2, nullSRVs);
        }

        // Unbind RTV before present
        ID3D11RenderTargetView *nullRTV = nullptr;
        m_context->OMSetRenderTargets(1, &nullRTV, nullptr);
    }

    // ── Stage C: present ──────────────────────────────────────────────────────
    LARGE_INTEGER t0, t1, freq;
    QueryPerformanceCounter(&t0);
    HRESULT hr = m_swapChainOutput->Present(1, 0);
    QueryPerformanceCounter(&t1);
    QueryPerformanceFrequency(&freq);

    if (outPresentBlockMs)
        *outPresentBlockMs = ((double)(t1.QuadPart - t0.QuadPart) * 1000.0)
                           / (double)freq.QuadPart;

    return SUCCEEDED(hr);
}
