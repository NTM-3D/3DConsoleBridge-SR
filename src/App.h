#pragma once

#include "Capture.h"
#include <memory>
#include <string>
#include <vector>
#include <cstdint>
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

struct ImFont;

class Renderer;
class Capture;

class App {
public:
  App();
  ~App();

  bool Initialize(HINSTANCE hInstance, int nCmdShow);
  int Run();

private:
  static LRESULT CALLBACK SettingsWndProc(HWND hWnd, UINT msg, WPARAM wParam,
                                          LPARAM lParam);
  static LRESULT CALLBACK OutputWndProc(HWND hWnd, UINT msg, WPARAM wParam,
                                        LPARAM lParam);

  void RenderSettingsUI();
  void StartCapture();
  void StopCapture();
  void RenderOutput();
  void RefreshDeviceList();
  void RefreshFormatList();
  void RenderPerformanceOverlay();

  HINSTANCE m_hInstance = nullptr;
  HWND m_hwndSettings = nullptr;
  HWND m_hwndOutput = nullptr;

  bool m_bRunning = false;
  bool m_bCaptureActive = false;
  bool m_cursorHidden = false;
  bool m_cursorTrackingInitialized = false;
  DWORD m_lastCursorMoveTickMs = 0;
  POINT m_lastCursorPos = {0, 0};

  struct ImGuiContext* m_imguiContext = nullptr;
  struct ImGuiContext* m_overlayContext = nullptr;

  std::unique_ptr<Renderer> m_renderer;
  std::unique_ptr<Capture> m_capture;

  struct ImFont *m_boldFont = nullptr;

  // UI State
  int m_selectedDeviceIdx = 0;
  int m_selectedFormatIdx = 0;
  int m_inputStereoMode = 0; // 0=Frame Packing, 1=Half SBS, 2=Half TAB
  int m_inputHalfFull = 0;   // 0=Half, 1=Full
  float m_fullBarSize = 0.25f;
  int m_fpTopEyeLines = 529;
  int m_fpBottomEyeLines = 528;
  float m_fpEyeAlign = -1.0f;
  bool m_bBypassTransformation = false;
  bool m_bWeaveEnabled = true;
  bool m_bShowOverlay = false;

  std::vector<CaptureFormat> m_availableFormats;
  std::vector<CaptureDeviceInfo> m_availableDevices;

  // Performance tracking
  double m_inputFps = 0.0;
  double m_outputFps = 0.0;
  double m_latencyMs = 0.0;
  UINT32 m_outputFrameCount = 0;
  double m_captureToSubmitMs = 0.0;
  double m_presentBlockMs = 0.0;
  double m_totalPipelineMs = 0.0;
  Capture::LatestFrameInfo m_lastDequeuedFrameInfo;
  bool m_hasLastDequeuedFrameInfo = false;
  uint64_t m_lastPresentedSerial = 0;
  UINT32 m_lastInputFrameCount = 0;
  double m_lastFpsUpdateTime = 0.0;
  LARGE_INTEGER m_qpcFreq = {0};
  DWORD m_lastSettingsPresentTickMs = 0;
  DWORD m_captureSettingsPresentIntervalMs = 66; // ~15 FPS settings UI while capture is active

  Microsoft::WRL::ComPtr<ID3D11RenderTargetView> m_overlayRTV;
  Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_overlaySRV;
};
