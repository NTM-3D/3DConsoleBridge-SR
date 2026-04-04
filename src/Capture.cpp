#include "Capture.h"
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "mfreadwrite.lib")

class CaptureCallback : public IMFSourceReaderCallback {
public:
  CaptureCallback(Capture *parent) : m_parent(parent), m_refCount(1) {}

  STDMETHODIMP QueryInterface(REFIID iid, void **ppv) override {
    if (!ppv)
      return E_POINTER;
    if (iid == IID_IUnknown || iid == IID_IMFSourceReaderCallback) {
      *ppv = static_cast<IMFSourceReaderCallback *>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override {
    return InterlockedIncrement(&m_refCount);
  }
  STDMETHODIMP_(ULONG) Release() override {
    ULONG uCount = InterlockedDecrement(&m_refCount);
    if (uCount == 0)
      delete this;
    return uCount;
  }

  STDMETHODIMP OnReadSample(HRESULT hrStatus, DWORD dwStreamIndex,
                            DWORD dwStreamFlags, LONGLONG llTimestamp,
                            IMFSample *pSample) override {
    if (SUCCEEDED(hrStatus) && pSample) {
      LARGE_INTEGER qpc;
      QueryPerformanceCounter(&qpc);
      
      EnterCriticalSection(&m_parent->m_frameLock);
      m_parent->m_frameCount.fetch_add(1, std::memory_order_relaxed);
      m_parent->m_lastSampleQPC = qpc;
      LeaveCriticalSection(&m_parent->m_frameLock);
      ComPtr<IMFMediaBuffer> pBuffer;
      if (SUCCEEDED(pSample->GetBufferByIndex(0, &pBuffer))) {
        ComPtr<IMFDXGIBuffer> pDXGIBuffer;
        if (SUCCEEDED(pBuffer.As(&pDXGIBuffer))) {
          ComPtr<ID3D11Texture2D> pTexture;
          if (SUCCEEDED(pDXGIBuffer->GetResource(IID_PPV_ARGS(&pTexture)))) {
            ComPtr<ID3D11ShaderResourceView> srv;
            EnterCriticalSection(&m_parent->m_frameLock);
            auto it = m_parent->m_srvCache.find(pTexture.Get());
            if (it != m_parent->m_srvCache.end()) {
              srv = it->second;
            } else {
              ComPtr<ID3D11Device> device;
              pTexture->GetDevice(&device);
              if (SUCCEEDED(device->CreateShaderResourceView(pTexture.Get(),
                                                             nullptr, &srv))) {
                m_parent->m_srvCache[pTexture.Get()] = srv;
              }
            }

            m_parent->m_latestSample = pSample;
            m_parent->m_latestFrameSRV = srv;
            m_parent->m_frameSerial++;

            Capture::LatestFrameInfo frameInfo;
            frameInfo.srv = srv;
            frameInfo.serial = m_parent->m_frameSerial;
            frameInfo.sampleTimeSec = (double)qpc.QuadPart / (double)m_parent->m_qpcFreq.QuadPart;
            m_parent->m_frameQueue.push_back(frameInfo);
            while (m_parent->m_frameQueue.size() > m_parent->m_frameQueueMaxSize) {
              m_parent->m_frameQueue.pop_front();
            }
            LeaveCriticalSection(&m_parent->m_frameLock);
          }
        }
      }
    }

    // Always request next sample safely if we aren't stopping
    if (m_parent && !m_parent->m_isStopping &&
        !(dwStreamFlags & MF_SOURCE_READERF_ENDOFSTREAM)) {
      ComPtr<IMFSourceReader> reader;
      EnterCriticalSection(&m_parent->m_frameLock);
      reader = m_parent->m_sourceReader;
      LeaveCriticalSection(&m_parent->m_frameLock);

      if (reader) {
        reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr,
                           nullptr, nullptr, nullptr);
      }
    }
    return S_OK;
  }

  STDMETHODIMP OnFlush(DWORD dwStreamIndex) override { return S_OK; }
  STDMETHODIMP OnEvent(DWORD dwStreamIndex, IMFMediaEvent *pEvent) override {
    return S_OK;
  }

private:
  Capture *m_parent;
  ULONG m_refCount;
};

Capture::Capture() {
  InitializeCriticalSection(&m_frameLock);
  MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
  QueryPerformanceFrequency(&m_qpcFreq);
}

Capture::~Capture() {
  StopDevice();
  DeleteCriticalSection(&m_frameLock);
  MFShutdown();
}

bool Capture::Initialize(ComPtr<ID3D11Device> dx11Device) {
  if (FAILED(MFCreateDXGIDeviceManager(&m_resetToken, &m_dxgiManager)))
    return false;
  if (FAILED(m_dxgiManager->ResetDevice(dx11Device.Get(), m_resetToken)))
    return false;
  m_callback = new CaptureCallback(this);
  return true;
}

std::vector<CaptureDeviceInfo> Capture::EnumerateDevices() {
  std::vector<CaptureDeviceInfo> devices;
  ComPtr<IMFAttributes> pAttributes;
  if (FAILED(MFCreateAttributes(&pAttributes, 1)))
    return devices;

  pAttributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                       MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);

  IMFActivate **ppDevices = nullptr;
  UINT32 count = 0;
  if (SUCCEEDED(MFEnumDeviceSources(pAttributes.Get(), &ppDevices, &count))) {
    for (UINT32 i = 0; i < count; i++) {
      WCHAR *name = nullptr;
      UINT32 length = 0;
      if (SUCCEEDED(ppDevices[i]->GetAllocatedString(
              MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &length))) {
        CaptureDeviceInfo info;
        info.name = name;
        CoTaskMemFree(name);

        WCHAR *symLink = nullptr;
        if (SUCCEEDED(ppDevices[i]->GetAllocatedString(
                MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
                &symLink, &length))) {
          info.symbolicLink = symLink;
          CoTaskMemFree(symLink);
        }
        devices.push_back(info);
      }
      ppDevices[i]->Release();
    }
    CoTaskMemFree(ppDevices);
  }
  return devices;
}

std::vector<CaptureFormat>
Capture::GetSupportedFormats(const std::wstring &symbolicLink) {
  std::vector<CaptureFormat> formats;

  ComPtr<IMFAttributes> pAttributes;
  MFCreateAttributes(&pAttributes, 2);
  pAttributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                       MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
  pAttributes->SetString(
      MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
      symbolicLink.c_str());

  ComPtr<IMFMediaSource> pSource;
  if (FAILED(MFCreateDeviceSource(pAttributes.Get(), &pSource)))
    return formats;

  ComPtr<IMFSourceReader> pReader;
  if (FAILED(MFCreateSourceReaderFromMediaSource(pSource.Get(), nullptr,
                                                 &pReader)))
    return formats;

  DWORD dwMediaTypeIndex = 0;
  while (true) {
    ComPtr<IMFMediaType> pType;
    if (FAILED(pReader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                                           dwMediaTypeIndex, &pType)))
      break;

    GUID majorType;
    if (SUCCEEDED(pType->GetMajorType(&majorType)) &&
        majorType == MFMediaType_Video) {
      UINT32 width, height;
      if (SUCCEEDED(MFGetAttributeSize(pType.Get(), MF_MT_FRAME_SIZE, &width,
                                       &height))) {
        UINT32 fpsNum, fpsDen;
        if (SUCCEEDED(MFGetAttributeRatio(pType.Get(), MF_MT_FRAME_RATE,
                                          &fpsNum, &fpsDen))) {
          float fps = (float)fpsNum / (float)fpsDen;

          bool duplicate = false;
          for (const auto &f : formats) {
            if (f.width == width && f.height == height &&
                f.fpsNumerator == fpsNum && f.fpsDenominator == fpsDen) {
              duplicate = true;
              break;
            }
          }

          if (!duplicate) {
            CaptureFormat fmt;
            fmt.width = width;
            fmt.height = height;
            fmt.fpsNumerator = fpsNum;
            fmt.fpsDenominator = fpsDen;

            char buf[128];
            sprintf_s(buf, "%dx%d @ %.2f fps", width, height, fps);
            fmt.name = buf;
            formats.push_back(fmt);
          }
        }
      }
    }
    dwMediaTypeIndex++;
  }

  return formats;
}

bool Capture::StartDevice(const std::wstring &symbolicLink, int formatIndex) {
  m_isStopping = false;
  EnterCriticalSection(&m_frameLock);
  m_frameQueue.clear();
  m_frameSerial = 0;
  m_frameCount.store(0, std::memory_order_relaxed);
  m_lastSampleQPC = {0};
  LeaveCriticalSection(&m_frameLock);

  ComPtr<IMFAttributes> pAttributes;
  MFCreateAttributes(&pAttributes, 3);
  pAttributes->SetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK, m_callback.Get());
  pAttributes->SetUnknown(MF_SOURCE_READER_D3D_MANAGER, m_dxgiManager.Get());
  pAttributes->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING,
                         TRUE);

  ComPtr<IMFAttributes> pDeviceAttrs;
  MFCreateAttributes(&pDeviceAttrs, 2);
  pDeviceAttrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,
                        MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
  pDeviceAttrs->SetString(
      MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,
      symbolicLink.c_str());

  ComPtr<IMFMediaSource> pSource;
  if (FAILED(MFCreateDeviceSource(pDeviceAttrs.Get(), &pSource)))
    return false;

  if (FAILED(MFCreateSourceReaderFromMediaSource(
          pSource.Get(), pAttributes.Get(), &m_sourceReader)))
    return false;

  ComPtr<IMFMediaType> pSelectedType;
  if (FAILED(m_sourceReader->GetNativeMediaType(
          MF_SOURCE_READER_FIRST_VIDEO_STREAM, (DWORD)formatIndex,
          &pSelectedType)))
    return false;
  if (FAILED(m_sourceReader->SetCurrentMediaType(
          MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, pSelectedType.Get())))
    return false;

  ComPtr<IMFMediaType> pOutType;
  if (SUCCEEDED(MFCreateMediaType(&pOutType))) {
    pOutType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    pOutType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    m_sourceReader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,
                                        nullptr, pOutType.Get());
  }

  m_sourceReader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr,
                             nullptr, nullptr, nullptr);
  return true;
}

void Capture::StopDevice() {
  m_isStopping = true;

  ComPtr<IMFSourceReader> readerToRelease;
  EnterCriticalSection(&m_frameLock);
  readerToRelease = m_sourceReader;
  m_sourceReader.Reset();
  m_latestFrameSRV.Reset();
  m_latestSample.Reset();
  m_frameQueue.clear();
  m_srvCache.clear();
  LeaveCriticalSection(&m_frameLock);

  // Safely release the source reader outside the lock to prevent deadlock with
  // OnReadSample
  readerToRelease.Reset();
}

ComPtr<ID3D11ShaderResourceView> Capture::GetLatestFrameSRV() {
  ComPtr<ID3D11ShaderResourceView> srv;
  EnterCriticalSection(&m_frameLock);
  srv = m_latestFrameSRV;
  LeaveCriticalSection(&m_frameLock);
  return srv;
}

UINT32 Capture::GetInputFrameCount() {
  return m_frameCount.load(std::memory_order_relaxed);
}

bool Capture::GetLatestFrameInfo(LatestFrameInfo &outInfo) {
  bool hasFrame = false;
  EnterCriticalSection(&m_frameLock);
  outInfo.srv = m_latestFrameSRV;
  outInfo.serial = m_frameSerial;
  outInfo.sampleTimeSec = (double)m_lastSampleQPC.QuadPart / (double)m_qpcFreq.QuadPart;
  hasFrame = (m_latestFrameSRV != nullptr);
  LeaveCriticalSection(&m_frameLock);
  return hasFrame;
}

bool Capture::PopQueuedFrameInfo(LatestFrameInfo &outInfo) {
  bool hasFrame = false;
  EnterCriticalSection(&m_frameLock);
  if (!m_frameQueue.empty()) {
    outInfo = m_frameQueue.front();
    m_frameQueue.pop_front();
    hasFrame = true;
  }
  LeaveCriticalSection(&m_frameLock);
  return hasFrame;
}

double Capture::GetLastSampleTime() {
    double timeInSeconds = 0.0;
    EnterCriticalSection(&m_frameLock);
    timeInSeconds = (double)m_lastSampleQPC.QuadPart / (double)m_qpcFreq.QuadPart;
    LeaveCriticalSection(&m_frameLock);
    return timeInSeconds;
}
