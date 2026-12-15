# 港線追秒 · Harbor Rush

[開啟無盡挑戰](https://shaowai.github.io/harbor-rush/)

## 下載手把程式與接線圖

使用 Windows 桌機版 Chrome 及 NodeMCU-32S。只用鍵盤也能玩。

- [下載 HarborPad 1.4.1 Arduino IDE 程式包，含接線圖與說明](https://shaowai.github.io/harbor-rush/downloads/HarborPad-1.4.1.zip) 或 [查看 HarborPad.ino 原始碼](HarborPad/HarborPad.ino)
- [開啟互動接線圖](https://shaowai.github.io/harbor-rush/wiring/) 或 [列印三頁 A4 接線圖](wiring/HarborPad.pdf)
- [麵包板孔位](wiring/breadboard.png) · [電路原理](wiring/circuit.png) · [LCD 1602 接線](wiring/lcd1602.png) · [選配 microSD 接線](wiring/microsd.svg)

先斷電接線。雙鍵各有一腳接 GND，另一腳左鍵接 GPIO25、右鍵接 GPIO26。選配 B10K 旋鈕中腳接 GPIO34，外腳接 3V3 與 GND。雙 LED 接法見下方。

解壓縮後，用 Arduino IDE 開啟 `HarborPad/HarborPad.ino`，在開發板管理員安裝 Espressif Systems 的 ESP32 套件。選擇 NodeMCU-32S 與相同 COM 埠，上傳後關閉序列埠監控視窗。回到遊戲，按「連接手把」，放開按鍵後進入「手把檢測」確認版本及燈號。

## Mirotek LCD 1602 計分板

網頁 1.5.0 起，積分與結算總分只顯示在手把 LCD。網頁保留生命、距離、閃避、連擊、衝刺及排名。鍵盤與舊手把也能玩，結算後可下載 CSV 查看 `score` 欄位。

使用四針 LCM1602 IIC 背板，斷電後先核對[米羅模組電壓](https://shop.mirotek.com.tw/shop/400029/)，依 [LCD 接線圖](wiring/lcd1602.png) 擇一接線。

- **5 V 版**使用[雙向 I²C 電平轉換器](https://learn.sparkfun.com/tutorials/bi-directional-logic-level-converter-hookup-guide/all)。3V3 接 LV，穩定 5 V 接 HV 與 LCD VCC，所有 GND 共地。GPIO21 接 LV1、HV1 接 SDA。GPIO22 接 LV2、HV2 接 SCL。5 V 訊號不得直連 ESP32，原本的 3V3 電源軌也不可接 5 V。
- **3.3 V 專用版**須確認兩條訊號只上拉至 3.3 V。VCC 接 3V3，GND 共地，SDA 接 GPIO21，SCL 接 GPIO22。此版不可接 5 V。

用 Arduino IDE 上傳 HarborPad 1.4.1，使用內建 `Wire`，無須另裝 LCD 函式庫。上電時應顯示 `WAITING FOR GAME`。自動檢查 `0x27` 和 `0x3F`，其他相容背板可設定 `HARBOR_LCD_ADDR`。

### 背光亮但看不到字

1. 點「手把檢測」。若顯示「LCD 1602 已回應」，代表背板有回應，還需要目視確認文字。慢慢調整 LCD 背板藍色小方塊的十字螺絲，直到看得清楚。請保留車速旋鈕原來的設定。[米羅對比度說明](https://shop.mirotek.com.tw/iot/esp32-start-9/)
2. 按「測試 LCD」。手把螢幕應依序顯示 1111、2222、3333，接著回到 0 和 READY。測試不會產生遊戲成績。若找不到按鈕，請按 Ctrl+F5 重新載入遊戲。
3. HarborPad 1.4.0 若已偵測到 LCD 也能收到測試數字。升級到 1.4.1 後，連線和測試時都會重新初始化螢幕，並回報位址。若持續空白或只有方格，請斷電核對背板電壓及 16 個焊點。

第一列為 `SCORE` 和積分。第二列待命為 `READY`，行駛為 `RUN`，暫停為 `PAUSE`，結算為 `FINAL`。回主選單或再挑戰會歸零。若沒有偵測到 LCD，請斷電檢查接線與位址後重連。

## 遊戲操作

按 Enter 出發，沿著貨櫃碼頭、白塔海堤、跨港大橋一路累積積分。每公里換一個港景，最高難度為第 8 級。路線會繼續變化，沒有終點。

- 用 ← → 或 A、D 轉彎，放開自動加速。同按左右鍵或按空白鍵煞車。
- 每公尺 1 分。連續閃過障礙物依序得 100、200、300、400、500 分，第五次起每次 500 分。
- 依序通過三個青色標記，在出口前鬆開方向鍵與煞車，全程避免碰撞，即可衝刺一秒並獲得 300 分。
- 三條命用完會自動結算。碰撞扣一命、清空連擊，藍色護盾提供 2 秒保護。持續貼著護欄每 3 秒再扣一命，貼牆不給閃避分。
- Esc 暫停後可選「結算積分」保存當前成績。R 會放棄本局並重跑。主選單的「積分排行」顯示本機前五名。
- 音符按鈕控制背景音樂《Sunset Run》，喇叭控制提示音。
- 若有已安裝 HarborPad 韌體的 ESP32 手把，請用桌機 Chrome 點選「連接手把」，選擇對應的 USB 序列埠。
- 使用旋鈕時，先拔掉 USB，將三腳 B10K 電位器的兩個外腳分接 3V3 與 GND，中腳接 GPIO34。勿接 5 V。以 Arduino IDE 上傳 HarborPad 1.1.0 以上韌體，連接後點主選單「旋鈕調速」開啟。只有接好旋鈕才開啟這個選項。
- 出發前、倒數、行駛中、暫停時都能轉動旋鈕。設定範圍為 0～172 km/h，調至 0 會平順停車。暫停時可預設繼續後的車速。出彎衝刺會依比例提高速度，最高 206 km/h。
- 「手把檢測」可反轉方向和校正旋鈕範圍。旋鈕與自動加速分榜，舊版手把仍可使用自動加速。

## 手把雙 LED

HarborPad 1.3.0 支援兩顆外接 LED。斷電後把綠燈長腳經 470 Ω 電阻接 GPIO18，紅燈長腳經另一顆 470 Ω 電阻接 GPIO4，兩顆短腳接 GND。

- 綠燈在遊戲連線確認後恆亮，正常中斷時熄滅。若通訊異常中斷而手把仍有供電，約 2.5 秒後熄滅。
- 紅燈在碰撞扣命時快閃三次。在「手把檢測」按「試亮 LED」可單獨測試紅燈，綠燈保持亮起。

## 備份到 SD 卡

- 結算後或在「積分排行」按「下載 CSV」，可將最近一局的摘要存到電腦讀卡機中的 SD 卡。
- 手把若已裝 HarborPad 1.2.0 以上韌體且接有 3.3 V SPI microSD 模組，插入 FAT32 卡後可按「存到 SD 卡」。請先斷電接線，VCC、GND、CS、SCK、MISO、MOSI 依序接 3V3、GND、GPIO13、GPIO14、GPIO19、GPIO23。
- 「手把檢測」可開啟自動備份。每次結算都會在卡片根目錄的 `HARBOR.CSV` 追加一列。看到寫入成功後再斷電取卡。若寫入失敗，請在下一次結算前補存或下載 CSV。

此儲存庫提供可直接遊玩的單檔網站、手把韌體與接線圖。字型與圖示的授權資訊包含在 index.html。
