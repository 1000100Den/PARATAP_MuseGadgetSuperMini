# ビルドと検証の記録

## 前提確認（実測）
- ESP32-S3 SuperMini ×6台を esptool で実測：全台が ESP32-S3 (QFN56) rev v0.2 /
  Embedded Flash 4MB (XMC) / Embedded PSRAM 2MB (AP_3v3) で逐語一致。PSRAMなし個体の混入なし。

## ビルド（VM、ESP-IDF v6.0.3、トークンなし）
- `check_sizes`: `muse-gadget.bin` 0x161000 bytes、factory 0x3E0000 に対し **0x27F000 (64%) free**
  （判定基準「空き10%以上」を厳密判定で PASS）
- オーバーレイの全 CONFIG 行が生成 sdkconfig へ到達（19/19）
- パーティション生成結果: nvs 0x11000/0x6000、phy_init 0x17000/0x1000、factory 0x20000/0x3E0000（OTAなし）
- 独立レビュー（設計13判断との全量対比）: 全項目一致
- ファームウェア `muse-gadget.bin`: 1,445,888 bytes、md5 `1e481ebd769f7b493af148094fa361e7`、
  sha256 `87bcd42bf127513645a3e91fec54878b9ca610302901af0d7f1bea9a4fcb7db4`

## 実機検証（1台目、2026-12-05）
- 書き込み: 4ファイル全て `Hash of data verified.`
- 起動ログ（逐語抜粋）:
  - `link.main: Muse Gadget starting`
  - `link.led: LED status ready: addressable RGB (GPIO=48)`
  - `esp_psram: Found 2MB PSRAM device` / `Speed: 80MHz`
  - `spi_flash: flash io: dio`
  - `link.button: button ready (GPIO 0: ...)`
  - 版数 `1.0.0+g7e79a38c.dirty` がビルド記録と一致
- LED: アンテナ側の WS2812 が橙色に呼吸（advertising 状態、コード上 breathe 2000ms）。
  色の一致で GPIO48 と GRB 順序を実機確定
- BLE: `MuseGadget-XXXXXX` として advertising を確認
- ペアリング: トークン受理（バナー表示 `48 chars, sha256 …`）→ アプリでボタン確認 →
  Wi-Fi 接続 → LED 青→緑 → heartbeat が `setup=done wifi=up ws=up raw=up` で安定
- Muse 側の登録情報でも model_id / model_name / version が設計どおりであることを確認

## ble.* 有効化（light2-ble1、2台目、2026-12-05）
- 変更はオーバーレイ末尾の3行のみ（Cコード変更なし）:
  `CONFIG_HOMEHUB_BLE_PERSISTENT=y`、`CONFIG_HOMEHUB_BLE_COMMANDS=y`、`CONFIG_BT_NIMBLE_MAX_CONNECTIONS=3`
- ビルド: アプリ 1,511,424 bytes（0x171000）、空き 62.8%。独立レビューで全項目一致
  （到達照合、light1 からの不変条件、トークン非混入、パーティション表はバイト単位で同一）
- ファームウェア `muse-gadget.bin` md5 `0e7b38d8b73b456a9e3051787eb92ebc`、
  sha256 `b3c5e119b4c8d32bd75d4fbc9009d5fa73691b50655fe639e7cf6a551b6240b9`
- 実機検証: 書き込み・起動・ペアリング完了。heartbeat が `setup=done wifi=up ws=up raw=up ble=companion`
  で安定（light1 は `ble=off`）。接続時の内部RAMは int=96K / min=73K（light1 は 134K / 124K）
- Muse 側で登録コマンド14件（標準4＋ble.* 10件）を確認し、ble.state と ble.scan を実実行
  （ble.scan は8秒で5件検出、名前つきデバイスの同定を含む）

## 運用開始後の安定性調査（2台目、2026-12-05）
常駐運用の開始にあたり、設置環境と個体の切り分けを行った。詳細な生ログは非公開
（公開リポジトリの抽象化ルールによる）で、ここには結論のみを記す。

- 弱い電波環境（接続時 RSSI -62〜-64 dBm）では、接続状態の遷移を繰り返した末に
  応答しなくなる事象が1回発生した（パニック記録なし、電源再投入で復帰）。
- AP 付近（RSSI -25 dBm）では1時間の連続観察で heartbeat が全て正常、
  セッションリセット・Wi-Fi 切断とも0回で完全安定した。
  → 不安定化の主因は Wi-Fi 環境と判断し、常駐設置は AP 付近とした。
- 起動時の association 一時拒否は強い電波でも発生し、AP 側の挙動と判断（接続後は無影響）。
- 給電アダプタが不適合だと起動しない事象があり、実績のあるアダプタでの給電を必須とした。

## LED 表示に関する既知の問題（2台目）
- 接続が完全に正常な状態でも、ステータス LED が赤色のままになる事象が全ての起動で再現する。
  ログ上の状態（接続確立・heartbeat 正常）と LED の色が食い違うことを実測で確認したため、
  この個体では LED を状態表示として用いない。
- 原因が light2-ble1（BLE常駐の構成）固有か、この個体固有かは未切り分け。
  切り分けは、別個体に light2-ble1 を書き込む交差テストで今後行う。
- 対照個体（1台目、light1）では LED は期待どおりに表示された。両個体の接続時 RSSI は
  同水準であり、RF 感度の個体差は認められなかった。

## 既知の観察事項
- ペアリング遷移中に BLE 停止処理（nimble_host / ble_stop）で1回パニックし自動復帰（1台目）。
  認証情報は NVS に保存済みで再接続により完結。その後の連続稼働で再発なし。
  BLE常駐版（2台目）では同経路を通らず発生しなかった。
- 2台目で、Muse 側の初回 ble.state 呼び出し前後に原因未特定の再起動が1回（外的要因なし）。
  2回目以降の呼び出しは正常で、その後安定稼働。要監視。
- 重いコマンド（LAN 探索と BLE スキャン）の同時並行実行後にコマンド経路が応答しなくなる
  事象が1回あった（電源再投入で復帰、パニック記録なし）。コマンドは1つずつ順番に実行する。
- `esp_ota_ops: not found otadata` は単一アプリ構成では想定どおり（無害）。

## radio拡張 light3-radio1（2026-12-11〜12-18）
外付けセンサなしで内蔵アンテナのみを使う拡張として、3コマンドを追加した。
生ログ・識別子は非公開（抽象化ルール）で、ここには結論のみを記す。

- `radio.wifi_scan`: STA接続中のBSSID単位APスキャン（SSID/BSSID/チャネル/RSSI/認証/FTM対応フラグ）。
  既存のSSID単位スキャンでは情報が落ちるため、wifi_mgrにBSSID単位APIを追加した。
- `radio.rssi`: 自局APのRSSIを5秒周期でサンプリングし最大1時間保持する時系列。
- `radio.ble_presence`: 低デューティ（既定10%）連続スキャンの集計（在席検知向け）。
  アドレス種別判定、iBeacon/Eddystone解析、集計中の ble.scan は busy を返す。
- 実装: 新規モジュール `main/radio_ext.c/.h`、`CONFIG_PARATAP_RADIO_EXT` で有効化。
  既存ファイルへの変更は登録・ディスパッチ等のフックのみ。
- ビルド: アプリ 1,511,424 bytes、空き約63%。独立レビュー（設計と生成物の全量対比）を経て
  指摘事項を修正後に再ビルド。ファームウェア `muse-gadget.bin`
  md5 `049634afb8de57e5bf7648a72804c83c`、
  sha256 `68cd8c5f216c73f3059298cc5aabd959d59f58392543e5fcef02a8ccab4b737b`
- 実機検証（検証用個体）: コマンド17件、wifi_scan は切断なしで約3.2秒、
  自宅APを含めFTM responder対応APは近傍に無し。ble_presence 集計・busy制御・停止後の
  ble.scan 復帰を確認。iBeacon/Eddystone解析は近傍に発信源がなく実機未検証。
- 連続観察: 集計を常時稼働させたまま約6.4日連続稼働し再起動なし、
  内部RAM空き約91Kで低下傾向なし、取りこぼし0。サーバー側セッションリセットや
  Wi-Fi切断は全て自動復帰した。観察合格後、常駐ノードへ最小構成（集計は明示開始）で展開し、
  コマンド17件・wifi_scan・rssi・ble.scan の正常動作を確認した。

## LED表示の交差テスト結果（2026-12-11）
上記「LED表示に関する既知の問題」の切り分けとして、同一ファームウェア（light2-ble1）を
対照個体へ書き込んで比較した。対照個体は緑・連続点灯、対象個体は赤・連続点灯で、
表示の差はファームウェア起因ではなく個体側の表示経路に起因する疑いが強まった。
通信・BLE機能は正常なため、対象個体ではLEDを状態表示に用いない運用を継続する。
