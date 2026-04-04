#pragma once

#include <d3d11.h>
#include <dxgi1_2.h>
#include <windows.h>
#include <wrl/client.h>
#include <atomic>
#include <mutex>

using Microsoft::WRL::ComPtr;

enum class InputStereoMode { FramePacking = 0, HalfSBS = 1, HalfTAB = 2 };

// Forward-declare SR SDK types so this header stays free of SDK dependencies.
namespace SR {
    class SRContext;
    class IDX11Weaver1;
}
class SREventListenerImpl; // defined in Renderer.cpp

class Renderer {
public:
    Renderer();
    ~Renderer();

    // Phase 1 – call once at app start: creates D3D11 device, shaders, samplers
    bool Initialize(HWND hwndSettings);

    // Phase 2 – call once after Initialize(): creates SR context, view texture,
    //           event listener.  Does NOT create the weaver (needs output HWND).
    bool InitializeSR();

    // Called inside CreateOutputSwapChain() — creates weaver + calls srContext->initialize()
    bool CreateWeaverForWindow(HWND hwndOutput);

    // Releases weaver only (context + view texture survive so they can be reused)
    void DestroyWeaver();

    // Releases SR context, event listener, view texture, weaver
    void ShutdownSR();

    // True when the SR event listener has received a ContextInvalid event
    bool NeedsContextRecreation() const { return m_needsContextRecreation.load(); }

    // Destroys the old SR context+weaver and re-creates them (keeps D3D intact)
    bool RecreateContext();

    // Returns the SR display rectangle; valid after InitializeSR()
    bool GetSRDisplayRect(RECT &outRect);

    // Creates/destroys the output swap chain (also calls CreateWeaverForWindow /
    // DestroyWeaver)
    bool CreateOutputSwapChain(HWND hwndOutput);
    void DestroyOutputSwapChain();

    // Settings window frame
    void BeginSettingsFrame();
    void EndSettingsFrame();

    // Main render call:
    //   1. Renders the stereo-split shader into the internal view texture (SBS)
    //   2. Calls weave() to output to the swap chain back-buffer
    //   3. Presents
    bool RenderOutputFrame(
        ComPtr<ID3D11ShaderResourceView> inputTexture,
        ComPtr<ID3D11ShaderResourceView> overlayTexture,
        InputStereoMode mode, int inputHalfFull,
        float fullBarSize, int fpTopEyeLines, int fpBottomEyeLines,
        float fpEyeAlign,
        bool bypass, bool showOverlay, bool weaveEnabled, float parallax,
        double *outPresentBlockMs = nullptr);

    ComPtr<ID3D11Device>        GetDevice()  const { return m_device;  }
    ComPtr<ID3D11DeviceContext> GetContext() const { return m_context; }

private:
    bool CompileShaders();
    bool CreateSRContextInternal(double maxTimeSeconds);
    bool CreateViewTexture();

    // ── D3D11 ───────────────────────────────────────────────────────────────
    ComPtr<ID3D11Device>        m_device;
    ComPtr<ID3D11DeviceContext> m_context;

    // Settings window swap chain
    ComPtr<IDXGISwapChain1>      m_swapChainSettings;
    ComPtr<ID3D11RenderTargetView> m_rtvSettings;

    // Output window swap chain
    ComPtr<IDXGISwapChain1>      m_swapChainOutput;
    ComPtr<ID3D11RenderTargetView> m_rtvOutput;
    UINT m_outputWidth  = 0;
    UINT m_outputHeight = 0;
    HWND m_hwndOutput   = nullptr;

    // Stereo view texture used as weaver input (SBS: viewW*2 × viewH)
    ComPtr<ID3D11Texture2D>       m_viewTexture;
    ComPtr<ID3D11ShaderResourceView> m_viewTextureSRV;
    ComPtr<ID3D11RenderTargetView>   m_viewTextureRTV;
    int m_viewTextureWidth  = 0;  // per-view (half of total SBS width)
    int m_viewTextureHeight = 0;

    // Shader pipeline
    ComPtr<ID3D11VertexShader>  m_fullscreenVS;
    ComPtr<ID3D11PixelShader>   m_stereoPS;
    ComPtr<ID3D11PixelShader>   m_passthroughPS;
    ComPtr<ID3D11SamplerState>  m_sampler;
    ComPtr<ID3D11SamplerState>  m_pointSampler;
    ComPtr<ID3D11Buffer>        m_cbStereo;

    // ── LeiaSR ──────────────────────────────────────────────────────────────
    SR::SRContext*        m_srContext       = nullptr;
    SR::IDX11Weaver1*     m_srWeaver        = nullptr;
    SREventListenerImpl*  m_srEventListener = nullptr;

    std::recursive_mutex      m_srMutex;
    std::atomic<bool>         m_needsContextRecreation{false};
    bool                      m_srContextInitialized = false;
};
