# Phase 0 CLI Usage

## Build

```bash
brew install curl cmake        # one-time setup
cmake -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j 8
```

pugixml 與 Catch2 由 CMake FetchContent 自動下載（首次 configure 需要網路）。

## Run tests

```bash
ctest --test-dir build --output-on-failure
```

## Browse a server

```bash
./build/upnp-browser-cli browse \
  --server http://192.168.1.10:8200/rootDesc.xml \
  --object-id 0 \
  --output json
```

| 參數 | 說明 | 預設 |
|---|---|---|
| `--server` | rootDesc.xml URL（必填）| — |
| `--object-id` | UPnP ObjectID | `0` |
| `--browse-flag` | `BrowseDirectChildren` 或 `BrowseMetadata` | `BrowseDirectChildren` |
| `--starting-index` | pagination 起始值 | `0` |
| `--requested-count` | 數量上限，`0` = server 決定 | `100` |
| `--timeout` | request timeout 秒數 | `10` |
| `--output` | `json` 或 `table` | `json` |

Exit codes：`0` 成功、`1` UPnP / 網路錯誤、`2` 參數錯誤。

## End-to-end test with the mock server

不需要真實 UPnP server 也能驗證整條 pipeline：

```bash
python3 tools/mock_upnp_server.py 18200 &

./build/upnp-browser-cli browse --server http://127.0.0.1:18200/rootDesc.xml
./build/upnp-browser-cli browse --server http://127.0.0.1:18200/rootDesc.xml --object-id music
./build/upnp-browser-cli browse --server http://127.0.0.1:18200/rootDesc.xml --object-id bogus
# → Error [SoapFault 701]: No such object

kill %1
```

Mock server 提供：root 兩個 container、`music` 內兩個 audio item
（multi-res FLAC+MP3、unicode 標題）、其他 ObjectID 回傳 UPnP 701 fault。

## Mock MediaRenderer（control point 開發用）

`tools/mock_upnp_renderer.py` 是模擬的 UPnP MediaRenderer，供開發
「遠端控制 Renderer」功能時取代真實裝置（例如 Windows 版 foo_upnp）。
它只綁 `127.0.0.1`、不送 SSDP，區網上的其他裝置看不到它；它不播放
聲音，也不會下載推送過來的 URI，只用虛擬時鐘模擬傳輸狀態。

```bash
python3 tools/mock_upnp_renderer.py --port 18400 &
curl -s http://127.0.0.1:18400/description.xml   # MediaRenderer:1
curl -s http://127.0.0.1:18400/state             # 目前模擬狀態（JSON）
kill %1
```

提供的服務：AVTransport:1（SetAVTransportURI、SetNextAVTransportURI、
Play、Pause、Stop、Seek、Next、Previous、Get*Info）、
RenderingControl:1（音量、靜音）、ConnectionManager:1
（GetProtocolInfo）。行為依 UPnP AV 規格，細節見檔頭說明：

- Play 先經過 `TRANSITIONING`（`--transition-delay`，預設 0.5s）才到
  `PLAYING`。
- 曲目長度取自 metadata 中 `<res duration>`，沒有時用
  `--track-seconds`（預設 30s）。
- 播完時若有 SetNextAVTransportURI 就無縫接續，否則 `STOPPED` 並回到 0。
- 錯誤路徑測試用的 quirk 旗標：`--reject ACTION`（該 action 回 401，
  可重複）、`--require-metadata`（metadata 空白時 SetAVTransportURI 回
  402）、`--sink`（覆寫 GetProtocolInfo 的 Sink 清單）。

ctest 的 `e2e_mock_renderer`（`tests/e2e/run_renderer_e2e.py`）以真實
HTTP/SOAP 驅動這個 mock，確保它的行為穩定，可以當作 control point 的
test double。注意：mock 的行為不等於 foo_upnp Renderer 的實際行為，
最終仍需對真機驗證。

## Renderer 控制與 SSDP 探索（ADR-018）

```bash
# 探索區網上的 Renderer（預設 ST 為 MediaRenderer:1）；--describe 會抓 description
./build/upnp-browser-cli discover --describe
./build/upnp-browser-cli discover --target all      # renderer | server | root | all | <ST>

# 任何裝置都能查：服務、control URL；--scpd 會列出每個服務實際實作的 action
./build/upnp-browser-cli renderer info --renderer <description URL> --scpd

# Play To：從 MediaServer 取 item（BrowseMetadata），依 Renderer 的 Sink 清單選 res，
# 附 DIDL-Lite metadata 推送並播放
./build/upnp-browser-cli renderer load --renderer <renderer URL> \
    --server <rootDesc URL> --object-id <item id> --play
./build/upnp-browser-cli renderer load --renderer <renderer URL> --uri <url> --title <text> --next

./build/upnp-browser-cli renderer status   --renderer <renderer URL>
./build/upnp-browser-cli renderer pause    --renderer <renderer URL>   # play / stop / next / previous
./build/upnp-browser-cli renderer seek     --renderer <renderer URL> --to 0:01:30
./build/upnp-browser-cli renderer volume   --renderer <renderer URL> --set 30
./build/upnp-browser-cli renderer mute     --renderer <renderer URL> --set on
```

輸出一律為 JSON；exit code 與 `browse` 相同（0 成功、1 UPnP / 網路錯誤、
2 參數錯誤）。`renderer info` 對每個 action 失敗只記錄錯誤、不中止，方便對
真機做支援度盤點。完整選項見 `upnp-browser-cli renderer --help`、
`upnp-browser-cli discover --help`。

本機測試不需要真實裝置：

```bash
python3 tools/mock_upnp_server.py 18200 &
python3 tools/mock_upnp_renderer.py --port 18400 --ssdp-port 18401 &
./build/upnp-browser-cli discover --ssdp-address 127.0.0.1:18401 --describe
./build/upnp-browser-cli renderer load --renderer http://127.0.0.1:18400/description.xml \
    --server http://127.0.0.1:18200/rootDesc.xml --object-id plain-track --play
```

`--ssdp-port` 讓模擬 Renderer 回應「以 unicast 送到 127.0.0.1」的 M-SEARCH，
不加入 multicast group，仍不會被區網看到。ctest 的 `e2e_renderer_cli`
（`tests/e2e/run_renderer_cli_e2e.sh`）以這兩個 mock 驗證上述指令。

## Testing against a real server

MiniDLNA / ReadyMedia：

```bash
# rootDesc.xml 通常在 port 8200
./build/upnp-browser-cli browse --server http://<nas-ip>:8200/rootDesc.xml --output table
```

Jellyfin（需啟用 DLNA plugin）：

```bash
./build/upnp-browser-cli browse --server http://<server-ip>:8096/dlna/<udn>/description.xml
```

找 rootDesc URL 的方式：檢查 server 文件，或用 `gssdp-discover` /
Wireshark 觀察 SSDP NOTIFY 內的 `LOCATION` header。

## Known limitations

- 不自動翻頁（ADR-012）：`total_matches > number_returned` 時，
  用 `--starting-index` 手動取下一頁。
- 不支援 SSDP discovery（設計上排除，見 docs/02）。
- 不支援 HTTP authentication。
- `albumArtURI` 若是 relative URL，原樣輸出，不解析。
- 尚未對真實 MiniDLNA / Jellyfin / Plex 驗證（僅 mock server）。
  相容性狀態依 docs/09 的原則標記為 unknown。

## Next steps

- 對至少一台真實 server（MiniDLNA 優先）跑通 browse 並記錄到
  docs/10_compatibility_plan.md。
- M2：整理 core library API、補 mock HTTP server 的 C++ integration tests。
- M3：foobar2000 macOS component（Xcode project、Preferences、Browser panel）。
