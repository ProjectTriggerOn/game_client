<p align="center">
  <a href="./README.md">English</a> | 日本語
</p>

# TriggerOn Client

Direct3D 11 / Win32 ベースのマルチプレイヤー FPS ゲームクライアント。ゲーム内 UI（メニュー・HUD・設定）は HTML/CSS/JS で記述し、[Ultralight](https://ultralig.ht/) で描画しています。

サーバーは [game_server](https://github.com/ProjectTriggerOn/game_server) です。通信プロトコルを共有しているため、両方を揃えてリリースしています。

## 主な機能

- **Direct3D 11** による描画（ライティング、アンリット、スケルタルアニメーション対応 HLSL シェーダー）
- **64 Hz のサーバー権威型ネットコード**: ローカルプレイヤーはサーバーと*同じ*シミュレーションコード（game_server からミラーした `Shared/`）で 1 ティック 1 コマンドずつ予測し、スナップショットごとに照合・補正します。リモートプレイヤーはサーバーティック基準のタイムライン上で補間し、そのティックがそのままラグコンペンセーションで巻き戻す観測ティックになります
- **最大 10 人**（5v5 のチーム戦）: チームカラーのモデルをサーバーステートから描画
- **3 つの接続モード**: mock（オフライン）、local（LAN）、remote（インターネット）
- **スケルタルアニメーション**: ASSIMP によるモデル読み込み、スナップショットベースのクロスフェード + 加算ブレンディング対応
- **Ultralight による HTML/CSS/JS UI**: タイトルメニュー、ゲーム内 HUD、ポーズ / 設定オーバーレイを単一ページアプリ（SPA）として 3D シーンの上に合成。設定はエンジンへ即時反映（例: マウス感度）され、自動生成される `user_settings.toml` に保存されて次回起動時も維持されます。Debug ビルドでは `ui_src/` の変更をホットリロードします。
- **3D オーディオ**: バックエンド非依存のファサードの下に miniaudio を配置し、4 系統のミックスバス（SFX / UI / Music / Ambient）、優先度つき奪取に対応したボイスプール、TOML の音表を持ちます。ゲーム内の効果音（発砲・リロード・ジャンプ・着地・被弾・死亡・キル確定、プレイヤーごとの足音メトロノーム）は連続するサーバースナップショットの差分からクライアント側で導出するため、プロトコル変更は不要です。ローカルプレイヤー自身の発砲・リロード・ジャンプ・着地の音は予測系から鳴らすので、往復遅延の影響を受けません。バス音量は即時反映の設定です。
- **リコイルと射撃感**: 見た目だけ跳ね上がるパンチ、実際に狙点がずれるキック、ブルームは共有シミュレーションの状態（`Shared/recoil_math.h`、`fireCounter` から決定的に算出、乱数なし）なので、予測したリコイルがそのままサーバーのリコイルです。クロスヘアは実際の拡散コーンに追従し、ADS 中はフェードアウト。ヒットマーカーと被弾時のビネットも備えます。
- **着弾エフェクト**: 予測した射線をマップのコライダーに対してレイキャストし、面に沿った弾痕デカール（固定長リングバッファ）と火花パーティクルを生成します。
- **レッドドットサイト**: 一人称 / 三人称の武器サイトに描画され、大きさは `weapon.reticle_scale` で即時変更できます。
- **HUD のマッチ進行表示**: チームスコア、キルフィード、スコアボード、試合終了時のリザルト画面をすべてスナップショットから導出します。
- **サーバーと共有する `.map` 形式**: `[network].map` が指すファイルを `resource/maps/` から読み込み（同梱の config では `yard`）、接続時にサーバーの `MAP_INFO` の当たり判定チェックサムと実際に読み込んだマップを照合します。

## 動作環境

- **OS**: Windows 10 以降
- **IDE**: Visual Studio 2022（プラットフォームツールセット v143）
- **C++ 規格**: C++17
- **Ultralight SDK 1.4.0**（win-x64）: `ThirdParty/ultralight/` に同梱（`include/`・`lib/`・`resources/`）。4 つのランタイム DLL（`Ultralight.dll`・`UltralightCore.dll`・`WebCore.dll`・`AppCore.dll`）を `ThirdParty/ultralight/bin/` に置く必要があります（ポストビルドで実行ファイルの隣にコピーされます）。SDK は <https://ultralig.ht/> から取得してください。

## ビルド

**Visual Studio:**

`TriggerOn.sln` を開き、構成を **Release | x64** にしてビルドします。

**コマンドライン:**

```
msbuild TriggerOn.sln /p:Configuration=Release /p:Platform=x64
```

ポストビルドステップでは以下を行います。

- HLSL シェーダーを `.cso` にコンパイル（UI 合成用の `ui_vs` / `ui_ps` を含む）し、`resource/shader/` にコピー
- Ultralight の DLL と `assimp-vc143-mt.dll` を実行ファイルの隣（`$(TargetDir)`）にコピーし、ビルドツリーのまま起動できるようにする（配布 zip ではこれらは `bin/` に入ります）
- **Release** のみ: `ui_src/` を `resource/ui/` に、`ThirdParty/ultralight/resources/` を `resource/ultralight/resources/` にミラーリングしてビルド成果物に同梱

**Debug** ではどちらもソースツリーから直接読み込むため、ホットリロードが使えます。

コンパイラオプションは `cl_common.props`（全プロジェクトが import）に集約しています。`/fp:precise` を固定し、`/fp:fast` / `/fp:contract` は禁止です。クライアントの予測が Linux サーバーと同じ浮動小数点結果を出さないと、毎ティック「補正」が起きるためです。

### `Shared/` と浮動小数点の一致確認

`Shared/`（プロトコル、シミュレーション、入力 / 補間クロック、サーバーの `GameServer`）は game_server の特定コミットのバイト単位のコピーです。ここでは編集せず、サーバー側が変わるたびに削除して `git archive` で取り直し、単独のコミットにします。

`sim_digest`（`TriggerOn.sln` に含まれます）は固定のシナリオ群をシミュレートしてシナリオごとのハッシュを出力します。Release|x64 の出力は、同じ `Shared/` コミットに対するサーバー側 gcc の出力とバイト単位で一致しなければなりません。

```
msbuild TriggerOn.sln /t:sim_digest /p:Configuration=Release /p:Platform=x64
x64\Release\sim_digest.exe resource/maps/yard.map --out x64/logs/digest_msvc.txt
```

その後、サーバーの `digest_gcc_<commit>.txt` と `cmp` で比較します。

## 設定

実行ファイルの隣の `config/` フォルダにある `config/config.toml` を編集してください。各項目の説明は同ファイルのコメントにあり、以下は項目の一覧です。ゲーム内で変更した設定は `config/user_settings.toml`（自動生成のオーバーレイ）に書き出され、`config.toml` より優先されます。このファイルは手で編集するものではありません。

```toml
[network]
mode        = "mock"      # "mock" | "local" | "remote"
map         = "yard"  # resource/maps/<name>。サーバーの --map と一致させること
server_port = 7777
local_host  = "127.0.0.1"
remote_host = "127.0.0.1"

[client]
# 旧来のウィンドウサイズ。[display].width/height が 0 より大きい場合はそちらが優先されます。
window_width  = 1920
window_height = 1080

[display]
# mode / width / height / monitor_index は設定画面の APPLY で適用され、15 秒以内に
# 確定しなければ自動で元に戻ります（黒画面になるモードでも復帰できます）。
# vsync / fov / max_fps は即時反映です。
mode          = "windowed"   # "windowed" | "borderless" | "exclusive"
width         = 1920         # 0 = ネイティブ / 自動
height        = 1080
aspect_ratio  = "all"        # UI 側のフィルタのみ: "all" | "16:9" | "16:10" | "21:9" | "4:3"
monitor_index = 0            # DXGI 出力インデックス（0 = プライマリ）
vsync         = true
fov           = 90.0         # FPS カメラの垂直 FOV（度）
max_fps       = 0            # フレーム上限、0 = 無制限

[weapon]
reticle_scale = 2.5          # レッドドットの表示倍率（即時反映）

[log]
enabled = true
root    = "logs"

[debug]
# 起動シーン: "game" | "title" | "ui_test" | "editor"
#   title   : Ultralight のタイトルメニュー（PLAY / SETTINGS / QUIT）
#   game    : そのままゲームプレイへ
#   ui_test : UI 開発用サンドボックス（ゲームプレイ・3D なし、入力はすべて UI へ）
#   editor  : レベルエディタ（Debug ビルド限定）
start_scene           = "title"
error_threshold       = 0.5     # 誤差がこの値以下の CORR 行は出力しない
log_every_correction  = false
log_jump_events       = true
log_softmode_state    = true
softmode_sample_ticks = 16

[audio]
# 5 項目とも即時反映（APPLY ボタン不要）。
master  = 0.8
sfx     = 1.0
ui      = 0.8
music   = 0.6
ambient = 0.5
```

### 接続モード

| モード | 説明 | サーバー要否 |
|--------|------|-------------|
| `mock` | インプロセスのモックサーバー。オフラインでもそのまま遊べます | 不要 |
| `local` | ENet UDP で `127.0.0.1` に接続 | 要（ローカル） |
| `remote` | ENet UDP で `remote_host` に接続 | 要（リモート） |

`local` / `remote` では ENet ホストは起動時に初期化されますが、**接続はしません**。
サーバーのマッチルームに参加するのはタイトルの PLAY、リザルトの NEXT MATCH を
押したときだけで、ゲームを抜ければ枠を解放します。サーバーは接続ピア数ではなく
参加済みプレイヤー数を数えるため、タイトル画面にいるだけのクライアントが枠を占有したり、
マッチ開始に必要な人数に数えられたりすることはありません。参加は短いハンドシェイク
（接続 → サーバーの `MAP_INFO` と当たり判定チェックサムを照合 → `JOIN_REQUEST` →
サーバーからの最初のスナップショット）で、完了するまでローディング画面を表示したまま
待ちます。そのため、ゲームプレイの最初のフレームでは必ずサーバー権威のワールド状態が
揃っています。5 秒以内に完了しなければタイムアウトし、ハングせずに切断状態で
制御を返します。PLAY を押し直せば再試行できます。

`mock` は**本物のサーバー**を動かします。専用サーバーと同じ `GameServer`
（`Shared/server/game_server.cpp`）をプロセス内で 64 Hz で回し（`Network/mock_host.*`）、
ENet の代わりにメモリ上のトランスポートでつなぎます。スクリプト制御のボット 9 体が
RED / BLUE に分かれて参加し、最寄りの敵を探して接近し、視界に入れば横移動しながら
バースト射撃し、リロードし、倒れてリスポーンします。サーバーから見れば普通の
コマンドを送ってくる普通のプレイヤーです。`MockNetwork` がこれを `INetwork` に
合わせるので、予測、照合、各クロック、補間、HUD、キルフィード、音の導出はすべて
本物のサーバーの挙動に対して動きます。マッチ進行も同じで、`COUNTDOWN`（5 秒）→
`PLAYING` → `ENDED`、NEXT MATCH で次のラウンドが始まります。

`mock` にネットワークはありません。スナップショットは遅延・ロス・順序入れ替わりなしで
届くので、遅延下の挙動は `local` / `remote` でしか確認できません。
`Game/tests/test_net_mock_session.cpp` が同じホストをヘッドレスで動かし、
セッション全体がきれいに回ること（再同期の連発なし、説明のつかない補正なし、
サーバー警告なし）を確認します。

#### プロトコルバージョン

ENet の接続要求には `PROTOCOL_VERSION`（2）が乗ります。別バージョン向けに
ビルドされたサーバーは `DisconnectReason::VERSION_MISMATCH` で接続を拒否し、HUD には
空のワールドではなく「Version mismatch — update the client」と表示されます。満員の
サーバーは `SERVER_FULL`（「Server full」）で拒否します。

## 操作方法

### ゲームプレイ

| 入力 | 操作 |
|------|------|
| `W` `A` `S` `D` | 移動 |
| マウス | 視点移動 |
| `Space` | ジャンプ |
| `左Shift`（押している間） | スプリント |
| マウス左ボタン（押している間） | 射撃（フルオート） |
| マウス右ボタン（押している間） | エイム / ADS |
| `R` | リロード |
| `E` | 武器点検（インスペクト） |
| `Tab`（押している間） | スコアボード |
| `Esc` | ポーズメニュー |
| `F1` | ネットコードオーバーレイ（後述） |

### メニュー

| 入力 | 操作 |
|------|------|
| マウス左ボタン | 決定 |
| `Esc` | ポーズ中: 再開 ／ 設定画面: 戻る |

### レベルエディタ（`[debug].start_scene = "editor"`、Debug ビルド限定）

| 入力 | 操作 |
|------|------|
| `左Alt` + マウスドラッグ | 左＝オービット／中＝パン／右＝ドリー |
| マウスホイール | ドリー（`Alt` 不要） |
| `Q` `W` `E` `R` | 選択／移動／回転／スケール ツール |
| `B` | カーソル位置の地面に 1×1×1 のボックスブラシを配置（グリッドスナップ） |
| `N` | カタログの現在のモデルをカーソル位置に配置し、コライダーを自動生成 |
| `[` `]` | カタログの前 / 次のモデル |
| `左Ctrl`（押している間） | グリッドスナップを反転 |
| `F` | 選択物にフレーム |
| `A` | マップ全体にフレーム |
| `Delete` | 選択物を削除 |
| `Ctrl` + `Z` / `Y` | 元に戻す / やり直す |
| `F9` / `F10` | `.map` の保存 / 再読み込み |

### UI サンドボックス（`[debug].start_scene = "ui_test"`）

`F5` タイトル ／ `F6` HUD ／ `F7` ポーズ ／ `F8` 設定。

### F1 のネットコードオーバーレイ

ゲームプレイ中に **F1** を押すと診断オーバーレイが出ます。Debug ビルドだけでなく配布
ビルドでも有効です。当たり判定のワイヤーフレーム（ローカルのカプセルが緑、リモートが赤、
ワールドの AABB は地面が青・壁がオレンジ、射線が黄）を、次のテキストと重ねて描画します。

- **Network**: 接続状態、RTT、パケットロス、期待値 64/s に対する受信レート、
  受理した連続サーバーティックの間隔、最新ティック
- **Lead**: サーバーが計測した自分のコマンドの先行量と入力クロックの目標先行量、
  サーバー側のアンダーラン数、クロック再同期の種類別回数（jump / pause / renumber）
- **Corrections**: 予測を補正した照合の回数、直近の誤差（m）、最新の予測ティック
- **Interp**: リモートの描画ティックと最新スナップショットからの遅れ（ティック数と
  ミリ秒）。これは各コマンドが報告する観測ティックでもあるので、このクライアントの
  射撃に対してサーバーが当たり判定を巻き戻す量そのものです
- **Player**: チーム、HP、プレイヤー / ウェポンステート、発砲カウンタと弾数
- **Audio**: バックエンドの状態、再生中のボイス数、直前のスナップショット差分から導出した
  イベント数、スペーシャライザーに渡しているリスナー姿勢
- **Remotes**: リモートプレイヤー 1 人につき 1 行。チーム、`INTERP` / `EXTRAP` /
  `NODATA`、タイムラインが持つ最新ティック、描画ティックがそこからどれだけ遅れているか

## 実行時に必要なファイル

配布 zip を展開した構成は以下のとおりです。

```
TriggerOn.exe
bin/                       # すべての DLL（下記参照）
├── Ultralight.dll  UltralightCore.dll  WebCore.dll  AppCore.dll
├── assimp-vc143-mt.dll    # モデル・アニメーション読み込み
└── msvcp140*.dll  vcruntime140*.dll   # VC++ 再頒布可能パッケージ
config/
├── config.toml            # 同梱のデフォルト設定（手書き用）
├── audio_catalog.toml     # 音表: ファイル・バス・ミックス / 空間化パラメータ
└── user_settings.toml     # 自動生成のオーバーレイ（実行時に作成）
logs/                      # 実行時に作成
├── ultralight.log
└── <timestamp>/*.log
resource/
├── audio/                 # モノラル 16bit 44.1kHz WAV（武器・キャラクター・UI・環境音）
├── maps/                  # マップデータ（default.map, yard.map）
├── model/                 # 3D モデル・アニメーション (.fbx)
├── shader/                # コンパイル済みシェーダー (.cso, ビルド時生成)
├── texture/               # テクスチャ (.png, .jpg)
├── ui/                    # HTML/CSS/JS UI（Release ビルド時に ui_src/ からミラー）
└── ultralight/resources/  # Ultralight エンジンリソース: cacert.pem, icudt67l.dat
```

Windows は exe の暗黙的インポートを `WinMain` より前に、しかも exe 自身のディレクトリからのみ解決します。DLL を `bin/` から読み込めるように、直接インポートしている DLL は遅延読み込みにし、exe は起動時に `bin\` を DLL 検索パスへ追加しています。

## ゲーム内 UI（`ui_src/`）

ゲーム内 UI は `ui_src/` にある素の HTML/CSS/JS による単一ページアプリ（SPA）で、ビルドツールもフレームワークも使いません。単一の Ultralight `View` を 3D シーンの上に合成し、`router.js` が常に 1 ページだけを表示します。どのページを表示するかは C++ 側が現在のゲームステートから決めます。

```
ui_src/
├── index.html             # SPA シェル（Ultralight のエントリポイント）
├── dev.html               # ブラウザ用エントリポイント（mock bridge + 開発オーバーレイ）
├── shared.css
├── router.js              # ページの表示切り替え + ライフサイクルフック
├── dev/
│   ├── README.md          # ブラウザでの UI 開発フロー
│   └── mock_bridge.js     # window.game.* のモック（dev.html からのみ読み込み）
├── fonts/                 # Saira, Share Tech Mono
└── pages/
    ├── title.{html,css,js}
    ├── settings.{html,css,js}
    └── game/
        ├── hud.{html,css,js}
        ├── pause.{html,css,js}
        └── result.{html,css,js}   # 試合終了時のリザルト画面
```

**Debug** ビルドでは `ui_src/` を直接読み込み、ファイル監視により再起動なしで編集を反映します（`.css` はその場でスタイルを再適用、`.html`/`.js` はページをリロードして現在のゲームステートに対応するページへ戻ります）。**Release** ビルドでは `resource/ui/` にミラーされたコピーを読み込みます。`dev.html` が C++ ブリッジの代わりを務めるので、UI をブラウザだけで開発することもできます（`ui_src/dev/README_JP.md` を参照）。

## テスト

**ネットコード。** `Game/tests/test_net_*.cpp` はコマンドビルダー、ローカル予測（照合、
クロック再同期の各経路）、リモートタイムライン、そして本物の `GameServer` とボットを
相手にしたヘッドレスのモックセッションを検証します。ゲームの Release と同じコード生成
フラグでビルドして実行するスクリプトがあります。

```
powershell -File tools/run_net_tests.ps1
```

各テストは必要な追加ソースを 1 行目（`// net-test-sources: ...`）に書いています。

**その他。** `Game/tests/` のほかのプログラムは、マップ I/O、デカール、パーティクル、
レイキャスト、動的クロスヘアの隙間、音表とスナップショット差分によるイベント導出を
検証します。これらは意図的に `TriggerOn.vcxproj` に含めておらず、各ファイルが独自の
`main` を持ち、VS 開発者プロンプトから `cl` で直接ビルドします。

```
cl /nologo /std:c++17 /EHsc /W4 /DPARTICLE_TEST_BUILD /I . /I Graphics Game\tests\test_particle.cpp Graphics\particle.cpp /Fe:_test_particle.exe
_test_particle.exe
```

各テストの正確なコマンドラインは、それぞれのファイル冒頭のコメントに記載しています。
リコイル計算そのものは `Shared/` の本体があるサーバー側でテストしています。

`test_session_join` は実際の `ENetClientNetwork` を起動中の `game_server` に対して動かし、
サーバー側のスイートでは検証できない部分を確認します: プロセスを起動しただけでは
どのマッチにも参加しないこと、`BeginJoinSession` がサーバーからのスナップショットを
受け取って初めて完了すること、スナップショットが 64 Hz で届くこと、サーバーが自分の
入力パケットを実行すること、未消費のスナップショットが上限を超えて溜まらないこと、
退出すれば枠が解放されること。`--version N` を付けると、誤ったプロトコルバージョンが
`VERSION_MISMATCH` で拒否されることだけを確認します。

```
game_server --port=7905 --map=yard.map
_test_session_join.exe --host <server> --port 7905
_test_session_join.exe --host <server> --port 7905 --version 1
```

## ディレクトリ構成

```
Audio/          miniaudio バックエンド、音表、スナップショット差分によるイベント導出
Core/           ウィンドウ、Direct3D 初期化、入力、設定、タイマー
Game/           ゲームループ、ローカルプレイヤーの表示、ステートマシン、シーン管理、マップ、着弾エフェクト、UI/マウスポリシー
Game/tests/     スタンドアロンな単体テスト（「テスト」を参照）
Graphics/       シェーダー、モデル (ASSIMP)、スプライト、テクスチャ、カメラ、ライティング、パーティクル、デカール、レティクル
Network/        INetwork、ENet クライアント、コマンドビルダー、ローカル予測、リモートタイムライン、モックホスト + ボット、リモートプレイヤー
Shared/         game_server からのミラー（ここでは編集しない）: プロトコル、シミュレーション、クロック、GameServer
UI/             Ultralight 統合: マネージャ、D3D11 合成、JS ブリッジ、入力キュー、ファイルシステム、ホットリロード
Shaders/        HLSL ソースファイル（3D + UI 合成）
ui_src/         HTML/CSS/JS UI 単一ページアプリ（「ゲーム内 UI」を参照）
tools/          オフライン補助ツール: .map コンバータ、FBX アニメーション情報ダンプ、音声変換スクリプト
ThirdParty/     ENet, ASSIMP, miniaudio, toml++, Ultralight
```

## クレジット

このプロジェクトで使用しているサードパーティ素材・ライブラリ:

- **Low Poly Shooter Pack**（Unity Asset Store）: キャラクター / 武器モデル、および `resource/audio/` 以下の音声素材
- **Saira** / **Share Tech Mono**（Google Fonts, SIL OFL 1.1）: `ui_src/fonts/` の UI 用書体
- **miniaudio**: オーディオ再生バックエンド（パブリックドメイン / MIT-0）
- **ENet**: 信頼性のある UDP ネットワーキング
- **Assimp**: モデルインポート
- **toml++**: 設定ファイルのパース
- **Ultralight**: HTML/CSS による UI 描画
- **DirectXTK `WICTextureLoader11`**（Microsoft, MIT）: WIC 画像を D3D11 テクスチャとして読み込み（`Graphics/`）
