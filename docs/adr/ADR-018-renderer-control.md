# ADR-018: 遠端控制 UPnP Renderer（新增 Control Point 角色）

**狀態：** Accepted
**日期：** 2026-12-05（使用者確認設計建議，見 issue #25）

## Context

使用者希望從 mac 版元件遠端控制網路上的其他 foobar2000，主要對端是
Windows 版 foobar2000 的 foo_upnp。`docs/01` 與 `docs/02` 原本把
「控制其他 UPnP Renderer」與「UPnP event subscription」列為非目標，
SSDP discovery 排在 M6。

2026-12-05 實測（Mac → `10.102.0.10`，foo_upnp 0.99.49）：

- Windows 端目前只宣告 MediaServer（`/DeviceDescription.xml`，port
  2333），服務為 ContentDirectory、ConnectionManager、
  X_MS_MediaReceiverRegistrar，以及私有的
  `urn:bubblesoft-com:service:Control:1`。這個私有服務的 SCPD 只有
  `Restart` action，無法控制播放。
- SSDP M-SEARCH 在使用者的區網可用（`upnp:rootdevice` 有回應），但
  MediaRenderer、AVTransport、OpenHome Product 都沒有回應。也就是
  foo_upnp 的 Renderer 目前沒有啟用。
- 因此 foo_upnp Renderer 實際實作哪些 AVTransport / RenderingControl
  action 仍然未知。

## Decision

1. **新增 Control Point 角色**，以標準 UPnP AV 協定控制遠端
   MediaRenderer：AVTransport:1 + RenderingControl:1，並用
   ConnectionManager:1 的 GetProtocolInfo 取得 Renderer 支援的格式。
   主要對端是 foo_upnp，但不寫死任何 foo_upnp 專屬行為；已知差異
   一律記錄為 quirk（`docs/10`）。不支援 OpenHome（v1）。
2. **功能範圍**：
   - (b) **Play To**：從 DMS Browser 選取曲目，推送到 Renderer 播放。
     **優先實作**，連同傳輸控制。
   - (a) **傳輸控制**：播放 / 暫停 / 停止 / 上下首 / seek / 音量 /
     靜音，作用在 Renderer 目前播放的內容。
   - 標準 AVTransport 無法瀏覽或編輯 Renderer 端 foobar2000 自己的
     播放清單。Next / Previous 能否切換 foo_upnp 本機清單，待真機
     驗證（#27）後再記錄，不在設計上依賴。
3. **只推送 DMS 上的 URL**。不推送 Mac 本機檔案：那需要元件同時扮演
   MediaServer 提供 HTTP 串流，維持非目標。
4. **SSDP discovery 從 M6 提前**，與 Renderer 控制一起做。MediaServer
   也可以用同一套探索結果新增。手動輸入 device description URL 保留
   為後備路徑。
5. **狀態取得用輪詢，不做 GENA 事件訂閱（v1）**。背景 thread 依
   ADR-017 的模型，每秒呼叫 GetTransportInfo / GetPositionInfo。
   事件訂閱需要在 Mac 上開 HTTP callback server，並處理防火牆與續訂，
   v1 不揹。
6. **播放佇列由 Control Point 維護**。Renderer 支援
   SetNextAVTransportURI 時用它做無縫接續；不支援時（SCPD 沒有該
   action，或回 401），改在輪詢偵測到曲目結束（`STOPPED`）時推下一首。
7. **CurrentURIMetaData 一律附上 DIDL-Lite**（取自 Browse 結果，至少
   包含 title、class 與選定 `<res>` 的 protocolInfo），因為部分
   Renderer 不帶 metadata 就拒播。
8. **Resource 選擇考慮 Renderer 的 Sink 清單**：在 ADR-007 的優先序
   之上，先過濾掉 Renderer 沒宣告支援的 protocolInfo；Sink 清單無法
   取得時退回原本的選擇規則。
9. **開發與測試用 `tools/mock_upnp_renderer.py`**（#24）：只綁
   127.0.0.1、不送 SSDP，不干擾區網上的真實 Renderer。最終行為以
   foo_upnp 真機驗證為準。

## 工作拆分

| Issue | 內容 |
|---|---|
| #24 | 模擬 Renderer（test double） |
| #25 | 本 ADR 與範圍文件更新 |
| #26 | Core：通用 device description、SOAP action client、AVTransport / RenderingControl client、DIDL metadata writer、SSDP |
| #27 | CLI：renderer 子命令；對 mock 的 e2e；對 foo_upnp 真機驗證並收 fixture |
| #28 | Component UI：Renderer 選擇、傳輸控制列、「在 Renderer 上播放」 |

## Consequences

- Core library 仍不依賴 fb2k SDK；新的 client 沿用 `HttpClient` 與
  ADR-005 的例外階層（SOAP fault 走 `SoapFaultException`）。
- `DeviceDescriptionParser` 需要從「只找 ContentDirectory」改成解析
  全部服務；既有 API 以相容方式保留或一次性遷移，由 #26 決定。
- SSDP 需要 UDP multicast socket。macOS 上可能觸發「本機網路」權限
  提示（由 foobar2000 這個宿主 app 承擔），需在 #28 驗收時確認。
- 輪詢每秒兩個 SOAP 請求，對區網負擔可忽略；代價是狀態更新最多延遲
  約一秒。
- foo_upnp Renderer 的行為在 #27 真機驗證前都是未知；若發現它缺少
  關鍵 action（例如 Seek 或 SetNextAVTransportURI），以 quirk 與
  fallback 處理，不回頭修改本 ADR 的方向。

## Revision: component UI 實作細節（2026-12-05，issue #28）

- 控制列是 `DmsRendererBarController`（child view controller），renderer
  呼叫走自己的 serial queue，不排在 browse worker queue 之後（ADR-017
  的延伸）。HTTP timeout 5s／連線 3s，讓輪詢與按鈕在 Renderer 消失時
  快速失敗。
- 佇列邏輯是純 C++ 狀態機 `component::RendererQueue`（可單元測試）。
  輪詢結果若早於最近一次指令發出就丟棄，避免把「指令生效前」的狀態
  誤判為接手或曲目結束。
- 對 URI 的假設：Renderer 若從未原樣回報我們推送的 URI（例如改寫成
  自己的 proxy URL），佇列改為只看狀態、停用 SetNext、以「停止後推下一首」
  接續；曾回報過我們的 URI 之後才把陌生 URI 視為他人接手。foo_upnp 的
  實際行為待 #27 真機驗證。
- 「在 Renderer 上播放」對單一曲目會把同一 container 內、該曲目起的同層
  曲目一起排入佇列；對 container 排入直接子項曲目。
- 已選過的 Renderer（探索或手動輸入）與最後選擇的 Renderer 存在兩個
  fb2k cfg_var，格式同 server 清單（ADR-015）。

