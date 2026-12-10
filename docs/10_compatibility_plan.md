# UPnP / DLNA Server 相容性測試計畫

## 優先測試 Server

| Server | 優先級 | 理由 |
|---|---:|---|
| MiniDLNA / ReadyMedia | 高 | 輕量、常見、適合 baseline |
| Jellyfin DLNA | 高 | 開源媒體伺服器，常見 |
| Plex DLNA | 中 | 常見但 DLNA 行為可能較特殊 |
| Synology Media Server | 中 | NAS 使用者常見 |
| Asset UPnP | 中 | 音樂導向，適合高品質音樂庫 |
| BubbleUPnP Server | 中 | 進階 UPnP 場景 |
| Windows Media Sharing | 低 | 可後補 |

## 測試項目

- root Browse。
- child Browse。
- BrowseMetadata。
- pagination。
- 中文 / 日文 / 特殊字元。
- albumArtURI。
- multiple resource。
- HTTP Range。
- seek。
- large library。
- timeout / disconnect。

## Compatibility Matrix 格式

```markdown
| Server | Version | Browse | Playback | Metadata | Album Art | Pagination | Notes |
|---|---|---:|---:|---:|---:|---:|---|
| MiniDLNA | TBD | ✅ | ✅ | ✅ | TBD | TBD | baseline |
```

## 實測結果

依 docs/09 原則：未實測的項目標記 unknown，不宣稱支援。

| Server | Version | Browse | Playback | Metadata | Album Art | Pagination | Notes |
|---|---|---:|---:|---:|---:|---:|---|
| foobar2000 UPnP Media Server (foo_upnp) | 0.99.49 | ✅ | ✅* | ✅ | ✅ (URL 取得) | ✅ | 見下方 quirks |
| MiniDLNA / ReadyMedia | 1.3.3 | ✅ | ✅† | ✅ | ✅ | ✅ | 見下方 quirks；CLI + 元件級 2026-07-18 實測 |
| Jellyfin DLNA | — | unknown | unknown | unknown | unknown | unknown | 尚未實測 |
| Plex DLNA | — | unknown | unknown | unknown | unknown | unknown | 尚未實測 |

\* 2026-07-03 由 component（foo_dms_browser 0.1.0 in foobar2000 v2.25.8
macOS）實測：browser 加入 playlist 後可直接播放。此前 CLI 階段已由
HTTP HEAD 驗證 `Accept-Ranges: bytes` + 正確 `Content-Type`。
2026-07-17 由 component（0.2.0-dev，同環境 ARM64）實測 seek 可移動至
指定時間，播放狀態顯示 PCM 1411 kbps / 44100 Hz / stereo
（見 `docs/21_manual_test_checklist.md` E2E 紀錄）。

### foo_upnp 0.99.49 實測紀錄（2026-07-03）

CLI 對 `http://10.102.0.10:2333/DeviceDescription.xml` 全部通過：

- **root Browse**：3 個 container（播放列表 / 媒体库 / 播放流捕获）。
- **child Browse**：多層瀏覽正常（`0/0` → 309 個 playlist container → audio items）。
- **BrowseMetadata**：對單一 item 回傳完整 metadata。
- **pagination**：`--starting-index 100 --requested-count 5` 正確回傳
  `number_returned=5, total_matches=309`。
- **中文 / 日文標題**：正常（server 本身是簡中介面，含大量日文專輯名）。
- **albumArtURI**：absolute URL，直接可用。
- **multiple res**：每個 item 3 個 res（LPCM ×2 + WAV 轉碼 profile）。
  ResourceSelector 正確選 `audio/wav`（L16 不在優先清單 → fallback 規則生效）。
- **HTTP Range**：resource URL 回傳 `Accept-Ranges: bytes`。

### foo_upnp 0.99.49 服務盤點（2026-12-05，`renderer info --scpd`）

Renderer 仍未啟用，description 只有 MediaServer。各服務 SCPD 宣告的 action：

| 服務 | Actions |
|---|---|
| ContentDirectory:1 | Browse, GetSortCapabilities, GetSystemUpdateID, GetSearchCapabilities, Search |
| ConnectionManager:1 | GetCurrentConnectionInfo, GetProtocolInfo, GetCurrentConnectionIDs |
| X_MS_MediaReceiverRegistrar:1 | IsAuthorized, RegisterDevice, IsValidated |
| `urn:bubblesoft-com:service:Control:1` | Restart |

Renderer 啟用後的盤點見下一節。

### foo_upnp 0.99.49 Renderer 實測紀錄（2026-12-08～10，CLI 級，#27）

環境：Windows foobar2000 1.6.10 + foo_upnp 0.99.49（zh-CN），Mac 經
VPN（netbird）連線。控制端為 `upnp-browser-cli renderer …`。

**連線**

- Renderer 是另一個 root device，有自己的 HTTP port（實測 1102，
  foo_upnp 沒有設定項，重啟後是否固定未驗證），與 MediaServer（2333）
  分開。MediaServer 的 description 不會列出 Renderer。
- Renderer 的 description 在**根路徑** `http://<host>:<port>/`；
  `/DeviceDescription.xml` 回 404。
- friendlyName 為 `foobaka 渲染器 [<主機名>]`。
- 點對點 VPN 不轉送 multicast，SSDP 找不到；對該主機 UDP 1900 送
  unicast M-SEARCH 也沒有回應。此環境只能手動輸入 URL；port 可在
  Windows 用 `Get-NetTCPConnection -State Listen -OwningProcess
  (Get-Process foobar2000).Id` 查出。
- GENA 訂閱可用（`SUBSCRIBE …/AVTransport/<udn>/event.xml`），會送
  `TransportState` 的 LastChange。

**SCPD 宣告的 action**

| 服務 | Actions |
|---|---|
| AVTransport:1 | GetCurrentTransportActions, GetDeviceCapabilities, GetMediaInfo, GetPositionInfo, GetTransportInfo, GetTransportSettings, Next, Pause, Play, Previous, Seek, SetAVTransportURI, SetNextAVTransportURI, SetPlayMode, Stop |
| ConnectionManager:1 | GetCurrentConnectionInfo, GetProtocolInfo, GetCurrentConnectionIDs |
| RenderingControl:1 | GetVolume, SetVolume, GetMute, SetMute, GetVolumeDB, SetVolumeDB, GetVolumeDBRange, GetLoudness, SetLoudness, ListPresets, SelectPreset，以及一組影像相關的 Get/Set（Brightness、Contrast…） |

Sink：`audio/L16`、`mp3`、`x-mp3`、`mpeg`、`x-ms-wma`、`wma`、`mpeg3`、
`wav`、`x-wav`、`ogg`、`x-ogg`、`musepack`、`flac`、`x-flac`、`mp4`、
`m4a`、`aiff`、`x-aiff`、`basic`、`x-wavpack`、
`application/octet-stream`（皆 `http-get:*:<mime>:*`）。
`GetCurrentTransportActions` 固定回 `Play,Pause,Stop,Seek,Next,Previous`。

**各 action 的實際行為**（「回 OK」指 SOAP 回應成功）

| Action | 結果 |
|---|---|
| SetAVTransportURI + Play（對方 STOPPED） | 有效。`TRANSITIONING` → `PLAYING`，`TrackURI`、標題、長度都回報我們送的內容；曲目結束後回到 `STOPPED`。 |
| SetAVTransportURI + Play（對方正在播放本機播放清單） | 回 OK 但被忽略，不會來抓我們的 URL，繼續播本機曲目。 |
| SetAVTransportURI + Play（對方暫停在本機曲目） | 回 OK；`GetMediaInfo.CurrentURI` 變成我們的 URI，但 Play 只讓暫停中的本機曲目繼續播。 |
| Play（已在 PLAYING） | 從頭重播目前曲目。 |
| Pause | 回 OK 但被忽略，持續播放（使用者實際聽過確認；訂閱 GENA、換 User-Agent 也一樣）。 |
| Stop | 回 OK 但被忽略；對方播放中、暫停中都一樣。 |
| Seek（REL_TIME） | 來源支援 HTTP Range 時有效（對方以 `Range: bytes=<offset>-` 重新取檔）。來源不支援 Range 時從頭重播；來源是即時轉檔串流時 foobar2000 顯示「解码失败 (网络错误)」。 |
| Next / Previous | 控制的是對方 foobar2000 的**本機播放清單**，與我們送的 URI 無關；會讓對方開始播本機曲目，之後無法從遠端停止。 |
| SetNextAVTransportURI | 回 OK，`GetMediaInfo.NextURI` 會回報；但目前曲目播完後直接 `STOPPED`，不會接續。未設定時 `NextURI` 為 `NOT_IMPLEMENTED`。 |
| GetVolume / GetMute | 有效（0–100）。 |

**狀態回報**

- 對方播放本機曲目時，`GetPositionInfo.TrackURI` 是固定的佔位值
  `http://127.0.0.1/fail`，標題與長度是本機曲目的。可用這個值判斷
  「對方正在播自己的東西」。
- `AbsTime` 為 `NOT_IMPLEMENTED`，`RelCount`／`AbsCount` 為 2147483647。
- 取檔的 User-Agent 是 `foobar2000/1.6.10`；開始播放時會對同一個 URL
  連續開啟約 7 次（含一次 `Range: bytes=44-`）。

**同機 MediaServer 當來源會卡住**

把 foo_upnp 自己 MediaServer 的曲目（`…/content/<id>.wav?…&convert=wav`，
即時轉檔）推給同一個 foobar2000 的 Renderer，可以播放，但每次 Play 之後
整個 foobar2000 會停止回應 1～3 分鐘（AVTransport 請求逾時，
RenderingControl 仍回應），之後自行恢復。來源改為另一台機器上的靜態
檔案則完全不會卡。推測與上面「連續開啟約 7 次」加上同一程序內即時轉檔
有關，未進一步驗證。該 MediaServer 對每首曲目只提供轉檔後的資源
（`convert=lpcm`、`convert=wav`），沒有原始檔。

**對控制端的影響**

- 只能在對方 `STOPPED` 時開始 Play To；對方在播自己的東西時要請使用者
  先在對方停止。
- Pause／Stop 不可靠：送出後要用輪詢結果確認，沒有生效就要告知使用者。
- 自動接續不能依賴 SetNext，要用「停止後推下一首」（ADR-018 §6 已涵蓋）。
- 沒有佇列時，控制列的「上一首／下一首」會送 AVTransport Next／Previous，
  在 foo_upnp 上等於遙控對方的本機播放清單。

### foo_upnp quirks（相容性差異）

1. **Device description 路徑是 `/DeviceDescription.xml`**，不是 `rootDesc.xml`。
   手動輸入 URL 時需知道正確路徑。
2. **SOAP fault 用自訂 errorCode `404`（"File not found"）**，
   而非 UPnP 標準的 `701 No such object`。錯誤處理不可 hardcode 701。
3. **protocolInfo 的 contentFormat 可含參數**：
   `audio/L16;rate=44100;channels=2`。mimeType 欄位會包含完整參數字串，
   優先清單比對是 exact match，所以帶參數的 mime 走 fallback 路徑。
4. ObjectID 格式為路徑狀（`0/0/58/0I`），非 flat ID。
5. **SSDP 回應的 `SERVER` header 名稱被在地化**（2026-12-05，zh-CN Windows）：
   送出的是 `服务器: UPnP/1.0 DLNADOC/1.50 Platinum/1.0.4.2-bb`，不是
   `SERVER:`。底層是 Platinum UPnP SDK。探索時不可依賴 SERVER header；
   `parseSsdpResponse` 只要求 `LOCATION`（測試：`parses a real foo_upnp
   SSDP response`）。
6. **Renderer 的多個 AVTransport action 回成功但不執行**（Pause、Stop，
   以及對方非 STOPPED 時的 SetAVTransportURI）。詳見上方 Renderer 實測
   紀錄；控制端不可把 SOAP 成功當作指令已生效。
7. **Renderer description 在根路徑**，port 與 MediaServer 不同。

† 2026-07-18 元件級實測（foobar2000 v2.25.8 ARM64 + DMS Browser
0.2.0-dev）：browse → All Music 13 首（中日文標題正常）→ 加入 →
MP3 CBR 播放 + seek 正常；FLAC（`audio/x-flac`，100 kbps）可選可播；
封面縮圖顯示；`%artist%` 顯示 album artist（quirk #1，如實記錄）。

### MiniDLNA 1.3.3 實測紀錄（2026-07-18，CLI 級）

環境：docker `vladgh/minidlna`（OrbStack，port 對映 18300→8200），
media 為 ffmpeg 產生的 13 首含 tag 測試庫（12 MP3 + 1 FLAC，內嵌封面、
中日文標題）。Device description：`http://<host>:8200/rootDesc.xml`
（與 mock 相同路徑）。

- **root Browse**：4 個 container（Browse Folders / Music / Pictures /
  Video）。
- **child Browse**：`Music` → Album / All Music / Artist / Folders /
  Genre / Playlists / Recently Added；`All Music (1$4)` 13 首全對。
- **pagination**：`--starting-index 5 --requested-count 3` 正確回傳
  `number_returned=3, total_matches=13`。
- **metadata**：title / album / date（正規化為 `2024-01-01`）/
  originalTrackNumber 完整；artist 對應見 quirks。
- **中文 / 日文標題**：`第二首歌`、`三曲目のテスト` 正常。
- **albumArtURI**：absolute URL（`/AlbumArt/…jpg`），HTTP 200
  image/jpeg 可下載。
- **resource**：每 item 單一 `<res>`（不轉碼）；MP3 帶完整 DLNA 參數
  protocolInfo，FLAC 為 `audio/x-flac`（已在 ResourceSelector 優先
  清單）。duration/size/bitrate/sampleFrequency/nrAudioChannels 齊全。
- **HTTP Range**：`Accept-Ranges: bytes`，`Range: bytes=0-99` 回 206。
- **SOAP fault**：不存在的 ObjectID 回標準 `701 No such object`。
- **fixtures**：真實回應已入 repo —
  `tests/fixtures/didl_lite/minidlna_133_audio_items.xml`、
  `tests/fixtures/soap_responses/minidlna_133_browse_response.xml`，
  parser 回歸測試 `parses a real MiniDLNA 1.3.3 browse payload`。
- **元件級待測**（fb2k UI）：加入 playlist、播放、seek、封面顯示
  （可直接用上述 docker 環境，見 docs/21）。

### MiniDLNA quirks（相容性差異）

1. **ID3 tag 對應**：album artist（TPE2）放在 `upnp:artist`，
   track artist（TPE1）放在 `dc:creator` —— 與 foo_upnp 相反習慣。
   元件顯示的 `%artist%` 會是 album artist；不可假設 `upnp:artist`
   一定是曲目演出者。
2. **ObjectID 用 `$` 分隔**（`1$4$0`），並有 `refID` 屬性
   （同一曲目在多個 view 中互相引用）。
3. **protocolInfo 第 4 欄帶完整 DLNA 參數**
   （`DLNA.ORG_PN=MP3;DLNA.ORG_OP=01;…`）；mimeType 欄位（第 3 欄）
   維持乾淨，不影響優先清單比對。
4. **FLAC 的 mime 是 `audio/x-flac`**（非 `audio/flac`）。
5. **resource / albumArt URL 以 server 綁定介面的 IP 產生**
   （容器內為容器 IP）；跨 NAT / port-forward 環境需注意 URL
   可達性——這是部署議題而非元件缺陷。
6. **date 正規化**：tag 只有年份 `2024` 時回 `2024-01-01`。

## 跨網段說明

MVP 使用手動 `rootDesc.xml` URL，因此不依賴 SSDP discovery。  
後續若加入 SSDP discovery，跨 VLAN / VPN / routed network 可能會失效。文件必須明確說明此限制。
