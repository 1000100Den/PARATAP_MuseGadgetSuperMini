# SuperMini Light移植 — 設計メモ v1（2026-12-04）

一次情報調査（research/primary-A/B/C）に基づく実装判断の記録。実装は担当が直接行う。

## 確定した判断

| # | 項目 | 決定 | 根拠 |
|---|------|------|------|
| 1 | 土台SDK | 上流 facebookincubator/muse-gadget-sdk の新規クローン（本プロジェクトの sdk/）を使う。Notify側クローン（d47b574、ローカル変更あり）は使わない | 調査A/C：Notifyクローンは旧版＋他プロジェクトの未コミット変更が混入。新規クローンなら混入なしで、コミットを記録して固定できる |
| 2 | ボード名 `<name>` | `esp32-s3-supermini` | 移植ガイド§3：小文字＋ハイフンで全箇所（オーバーレイ名／board.sh／モデルID）に同名を再利用 |
| 3 | オーバーレイの起点 | `sdkconfig.espressif-s3-devkitc-1` を複製し、対照表（調査A §3）の変更行だけを変える | 移植ガイド§4「最も近いオーバーレイを複製しレイアウトを保つ」 |
| 4 | LED | バックエンドは DevKitC-1 と同じ `DEVKIT_GPIO27`、GPIO 38→**48**、RGB_ORDER=n 据え置き | 移植ガイド§5。GPIO48のSuperMini実機点灯は未確認（実機確認事項） |
| 5 | ボタン | `CONFIG_HOMEHUB_BUTTON_GPIO=0` 据え置き（active-low／内部プルアップは固定仕様で設定項目なし） | 調査C：DevKitC-1／CYD等の実例、Kconfig help と button.c 実装で確認 |
| 6 | Flash | 4MB（`FLASHSIZE_4MB=y`＋`"4MB"`） | 実測（INS-20261204-01、全6台） |
| 7 | Flashモード | **DIO**（`CONFIG_ESPTOOLPY_FLASHMODE_DIO=y`） | 移植ガイド§4「QIOだと分かっている場合以外はDIO」。XMCフラッシュのモードは一次情報で未確認のため安全側に倒す。CYDオーバーレイも同じ理由でDIO採用の実例あり。実機ブートで問題が出たら見直す |
| 8 | PSRAM | **QUAD維持**（`MODE_QUAD=y`／`MODE_OCT=n` を明示）。DevKitC-1のOCT行は持ち込まない | 実測：FH4R2のPSRAMはQSPI。defaultsもquad前提（調査A/B） |
| 9 | パーティション | 既存の `partitions_cyd_4mb.csv` をファイル名指定で**流用**する（自前CSVは作らない）。factory 0x20000／0x3E0000、OTAなし | 調査B：CSVはチップ非依存でC6／C3でも同型の出荷実績。CYDオーバーレイのPSRAMなし前提行（SPIRAM=n等）はコピーしない |
| 10 | モデルID | `paratap-esp32-s3-supermini`（仮決定）／ NAME は `PARATAP ESP32-S3 SuperMini` | **SDK内の記述に矛盾がある論点**。移植ガイド§4は `muse-gadget-<name>` 形式を示すが、protocols/DEVICE.md は `muse-` 始まりをSDK収録ボード用に予約とし、自分のハードウェアには独自プレフィックスを推奨する。後者（Museが読む契約側）を優先し独自プレフィックスにした。1行で変更可能なため、実機ペアリング前に最終確認する |
| 11 | ガイド | 既定の `main/guide.md` を使う（`CONFIG_MUSE_DEVICE_GUIDE` 行は置かない） | 調査C：Lightの既定ガイドがそのまま正しい場合、行自体が不要 |
| 12 | board.sh登録 | case分岐追加＋usageコメント2行追加＋`usage()` の sed 範囲を2行拡大。PORTSはDevKitC-1と同じネイティブUSBのglob | 移植ガイド§7、調査C |
| 13 | ビルド | トークンなしビルド。ESP-IDF v6.0.3 はVM既存（Notifyプロジェクト配下の esp-idf）を流用 | SDK前提条件。トークンは実機書き込み時に本人が投入する運用（Notifyと同型） |

## 判定基準
- オーバーレイの全CONFIG行が生成済み sdkconfig に到達していること（移植ガイド§8ステップ2の照合）
- `check_sizes` 行で空き **10%以上**（厳密判定、移植ガイド§8ステップ3）
- ビルドエラー 0

## 未確認事項（ビルド／実機で確定する）
- Lightバイナリが 0x3E0000 スロットに何%で収まるか → ビルドで確定
- S3＋CYDテーブル（phy_init 0x17000）でPHY init data解決が効くか → 実機ブートで確定
- GPIO48のWS2812実点灯とRGB順序 → 実機で確定
- モデルIDの最終形（#10）→ ペアリング前に本人が最終確認
