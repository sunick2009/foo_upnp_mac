# Fixtures

此目錄用於保存 parser tests 使用的 XML fixtures。

建議子目錄：

```text
device_descriptions/
soap_responses/
didl_lite/
```

## 來源說明

- `device_descriptions/foo_upnp_0.99.49_DeviceDescription.xml`：2026-12-05
  從 Windows 版 foobar2000 foo_upnp 0.99.49 實際抓取（僅 MediaServer，
  Renderer 未啟用）。friendlyName 中的主機名稱已替換為 `WIN-HOST`。
- `device_descriptions/mock_renderer_description.xml`：
  `tools/mock_upnp_renderer.py` 的輸出（排版過）。
- `device_descriptions/combo_server_renderer.xml`、`soap_responses/avt_*`、
  `soap_responses/cm_*`：依 UPnP AV 規格手寫，用於 Renderer 控制測試。
