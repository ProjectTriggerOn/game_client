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
- **スケルタルアニメーション**: ASSIMP によるモデル読み込み、スナップショットベースのクロスフェードと加算ブレンディング
- **Ultralight による HTML/CSS/JS UI**: タイトルメニュー、ゲーム内 HUD、ポーズ / 設定オーバーレイを単一ページアプリ（SPA）として 3D シーンの上に合成します。設定はエンジンへ即時反映され（例: マウス感度）、SAVE を押したとき（表示設定の変更は APPLY の後の KEEP）に自動生成される `user_settings.toml` へ書き出されて次回起動時も維持されます。Debug ビルドでは `ui_src/` の変更をホットリロードします。
- **3D オーディオ**: バックエンド非依存のファサードの下に miniaudio を置き、4 系統のミックスバス（SFX / UI / Music / Ambient）、優先度つき奪取に対応したボイスプール、TOML の音表を持ちます。ゲーム内の効果音（発砲・リロード・ジャンプ・着地・被弾・死亡・キル確定、プレイヤーごとの足音メトロノーム）は連続するサーバースナップショットの差分からクライアント側で導出するため、専用のプロトコルメッセージは不要です。ローカルプレイヤー自身の発砲・リロード・ジャンプ・着地・ADS の音は予測系から鳴らすので、往復遅延の影響を受けません。バス音量は即時反映の設定です。
- **リコイルと射撃感**: 見た目だけ跳ね上がるパンチ、実際に狙点がずれるキック、ブルームは共有シミュレーションの状態（`Shared/recoil_math.h`、`fireCounter` から決定的に算出、乱数なし）なので、予測したリコイルがそのままサーバーのリコイルです。クロスヘアは実際の拡散コーンに追従し、ADS 中はフェードアウト。ヒットマーカーと被弾時のビネットも備えます。
- **着弾エフェクト**: 予測した射線をマップのコライダーに対してレイキャストし、面に沿った弾痕デカール（固定長リングバッファ）と火花パーティクルを生成します。
- **レッドドットサイト**: 一人称 / 三人称の武器サイトに描画され、大きさは `weapon.reticle_scale` で即時変更できます。
- **HUD のマッチ進行表示**: チームスコア、キルフィード、スコアボード、試合終了時のリザルト画面をすべてスナップショットから導出します。
- **サーバーと共有する `.map` 形式**: `[network].map` が指すファイルを `resource/maps/` から読み込み（同梱の config では `yard`）、接続時にサーバーの `MAP_INFO` の当たり判定チェックサムと実際に読み込んだマップを照合します。

## 動作環境

- **OS**: Windows 10 以降
- **IDE**: Visual Studio 2022（プラットフォームツールセット v143）
- **C++ 規格**: C++17
- **PowerShell**: 取得スクリプトには PowerShell 7（`pwsh`）を使用します（Windows PowerShell 5.1 でも `powershell -File tools\...` で実行できます）
- **7-Zip または Windows 11 / Server 2022**: `tools/fetch_ultralight.ps1` は SDK のアーカイブを、7-Zip があればそれで、なければ組み込みの `tar.exe` で展開します
- **Python 3.10 以降と Pillow**: 素材パック関連のツールとそのテストに必要です
- **Ultralight SDK 1.4.0**（win-x64）: `tools\fetch_ultralight.ps1` が `ThirdParty/ultralight/` に取得します。4 つのランタイム DLL（`Ultralight.dll`・`UltralightCore.dll`・`WebCore.dll`・`AppCore.dll`）は `ThirdParty/ultralight/bin/` に置かれ、ポストビルドで実行ファイルの隣にコピーされます。SDK はスクリプトまたは <https://ultralig.ht/> から取得できます。

## ビルド

**Visual Studio:**

`TriggerOn.sln` を開き、構成を **Release | x64** にしてビルドします。

**コマンドライン:**

`msbuild` に PATH が通った Visual Studio 開発者用 PowerShell（または x64 Native Tools コマンドプロンプト）から実行します:

```
msbuild TriggerOn.sln /p:Configuration=Release /p:Platform=x64
```

**初回ビルド前**に、リポジトリのルートで取得スクリプトを一度だけ実行します:

```
pwsh tools\fetch_ultralight.ps1
```

スクリプトは公式の 1.4.0 SDK をダウンロードしてチェックサムを検証し、`ThirdParty/ultralight/` に展開します。SDK を使用すると Ultralight Free License Agreement（`ThirdParty/ultralight/license/LICENSE.txt`）に同意したものとみなされます。スクリプトがまだない古いチェックアウトでは、新しいチェックアウトから `-Client <path>` を付けて実行するか、スクリプトをコピーして使います。

ポストビルドステップでは以下を行います。

- HLSL シェーダーを `.cso` にコンパイル（UI 合成用の `ui_vs` / `ui_ps` を含む）し、`resource/shader/` にコピー
- Ultralight の DLL と `assimp-vc143-mt.dll` を実行ファイルの隣（`$(TargetDir)`）にコピーし、ビルドツリーのまま起動できるようにする（配布 zip ではこれらは `bin/` に入ります）
- **Release** のみ: `ui_src/` を `resource/ui/` に（ブラウザ専用の `dev.html` と `dev/`、Debug 専用のフラッド負荷 / ストレステストパネル `flood.js`・`flood.css` を除く）、`ThirdParty/ultralight/resources/` を `resource/ultralight/resources/` にミラーリングしてビルド成果物に同梱

**Debug** ではどちらもソースツリーから直接読み込むため、ホットリロードが使えます。

## 素材

ライセンス素材のモデル・テクスチャ・音声（Low Poly Shooter Pack とその他の入手元の一部のファイル）はこのリポジトリに含まれていません。素材がなくてもビルド・実行はできます。足りないモデルは代替素材として実寸の箱で描画され、一人称の腕と武器は表示されず、空は単色になり、音は鳴りません。代替素材は `resource/fallback/` にあり、`tools/gen_fallback_assets.py` と `tools/fallback_bounds.cpp` で生成しています。足りないファイルはログが有効な場合に `logs/<timestamp>/asset.log` に一度ずつ記録されます。

ライセンス素材を使って遊ぶには、リリース zip（`TriggerOn-<tag>.zip`）から変換済みパックを取り出します。

```
pwsh tools\fetch_assets.ps1
```

スクリプトはこのリポジトリの GitHub リリース zip をダウンロードします。既定の `-Tag latest` では latest リリースを取得し、404 が返った場合はドラフト以外の最新リリース（プレリリースを含む）にフォールバックして、選んだタグを表示します。その中の `resource/game.pak` だけを取り出して `resource/game.pak` に置き、このチェックアウトの `assets.lock` に対応するマニフェストがあることを確認します。`x64\Release\resource\` と `x64\Debug\resource\` が既に存在する場合はそれぞれの `game.pak` も更新するため、再ビルドせずに既存のビルドでそのまま使えます。リリースに単独の `game.pak` は公開されていません。1 つのリリースパックが `Core/asset_files.cpp` を含むすべてのクライアントコミットに対応します。

オプション: `-Client <path>` で対象のチェックアウトを指定（既定はスクリプトが置かれているチェックアウト）、`-Tag <tag>` で `latest` の代わりに特定のリリースタグを指定、`-Repository <owner/name>` で GitHub リポジトリを上書き（既定は `ProjectTriggerOn/game_client`）、`-Source <pak>` でローカルのパックファイルをコピー、`-Zip <zip>` でローカルのリリース zip からパックを取り出します。`-Source` と `-Zip` は同時に指定できず、指定するとダウンロードは行いません。スクリプトがまだない古いコミットでは、新しいチェックアウトから `-Client <path>` を付けて実行するか、スクリプトをコピーして使います。

非公開リポジトリ `game_assets` にアクセスできる場合は、このリポジトリの隣に clone し、クライアント側で次を実行します。

```
pwsh ..\game_assets\link.ps1
```

これは開発と変換のため、元のファイルをそのまま `resource\` に置きます。`assets.lock` には各クライアントコミットが対応する `game_assets` のコミットが書かれているので、コミットを切り替えたら再実行してください。スクリプトが `.git/info/exclude` を変更するのは、自身の目印付きブロックを追加または更新するときだけです（それ以外はファイルに触れません）。UTF-8（BOM なし）と既存の改行コードを保ち、クライアントが追跡しているファイルは削除せず、そのパスを報告します。リリース用ワークフローも `ASSETS_DEPLOY_KEY` シークレットに保存した読み取り専用のデプロイキーを使って同じリポジトリから変換済みパックを作ります。

ライセンス素材には元の形で公開してはいけないものがあります。`tools/pak_override.txt` に`<素材パス> = <置換ファイル>` を 1 行に 1 つずつ（`#` コメント可）記載すると、`build_pak.py` は既定で（`--override-file` で別ファイルを指定可能）そのパスのあるすべてのマニフェストに、クライアントリポジトリに含まれる置換ファイルを実素材と同じように変換して格納します。`test_asset_files.py --verify` は格納エントリが変換済みの置換ファイルと一致し、元のブロブがパックに含まれないことを確認します。現在は`resource/texture/cube_tex.png` を生成された無地グリッドの `resource/fallback/cube_tex.png` に置き換えています。

### ローカルテスト用の素材パック

Windows で Python 3.10 以降と非公開の素材リポジトリを用意し、ビルド前にクライアントのルートで実行します。

~~~powershell
python tools/build_pak.py --assets ../game_assets --output resource/game.pak
~~~

`--since <クライアントのコミット>` を付けると、そのコミットとローカルの各ブランチでそこから派生したコミットが使う素材をまとめられます。ツールは Git にコミット済みの素材を直接読み込みます。`--cook` を付けないパックは元の素材が圧縮された状態で入っているため、ローカルテスト専用です。公開しないでください。

MSBuild は `assets.lock` の値を実行ファイルに埋め込みます。コミットを切り替えたら再ビルドしてください。起動時に該当バージョンを選び、索引とデータのハッシュを検証します。破損やバージョンの不一致があると起動を中止します。個別の素材ファイルや代替素材を使う場合はパックを削除して再ビルドしてください。パックに対応する前のクライアントには個別のファイルが必要です。

x64 の Visual Studio 開発者用コマンドプロンプトで `python tools/test_build_pak.py` と `python tools/test_asset_files.py` を実行できます。実際の素材と照合するには、後者に `--verify resource/game.pak` と、作成時と同じ `--assets`、`--since` の指定を追加します。

実行用の形式に変換する場合は、Pillow をインストールし、x64 の Visual Studio 開発者用コマンドプロンプトから次のコマンドを実行します。履歴を含める場合は両方に同じ `--since` を指定してください。

~~~powershell
python tools/build_pak.py --assets ../game_assets --output resource/game.pak --cook
python tools/test_asset_files.py --assets ../game_assets --verify resource/game.pak
~~~

変換後もクライアントが参照するパスは同じです。変換済みのパックを読み込むには TRIGPAK2 対応のクライアントが必要です。リリース用ワークフローはこの形式のパックを作って公開しており、実行時の形式だけが入るため元の FBX・PNG・WAV や書き出し元のメタデータは含みません。

自動テストでは、起動前にテスト対象プロセスの環境変数 `TRIGGERON_NO_MOUSE=1` を設定すると、マウス入力とカーソルの拘束を無効にできます。ウィンドウの表示とキーボード入力には影響しません。

コンパイラオプションは `cl_common.props`（全プロジェクトが import）に集約しています。`/fp:precise` を固定し、`/fp:fast` / `/fp:contract` は禁止です。クライアントの予測が Linux サーバーと同じ浮動小数点結果を出さないと、毎ティック「補正」が起きるためです。

### `Shared/` と浮動小数点の一致確認

`Shared/`（プロトコル、シミュレーション、入力 / 補間クロック、サーバーの `GameServer`）は game_server の特定コミットのバイト単位のコピーです。ここでは編集せず、サーバー側が変わるたびに削除して `git archive` で取り直し、単独のコミットにします。

`sim_digest`（`TriggerOn.sln` に含まれます）は固定のシナリオ群をシミュレートしてシナリオごとのハッシュを出力します。Release|x64 の出力は、同じ `Shared/` コミットに対するサーバー側 gcc の出力とバイト単位で一致しなければなりません。

```
msbuild TriggerOn.sln /t:sim_digest /p:Configuration=Release /p:Platform=x64
mkdir x64\logs
x64\Release\sim_digest.exe resource/maps/yard.map --out x64/logs/digest_msvc.txt
```

その後、サーバーの `digest_gcc_<commit>.txt` と `cmp` で比較します。

## 設定

実行ファイルの隣の `config/` フォルダにある `config/config.toml` を編集してください。各項目の説明は同ファイルのコメントにあり、以下は項目の一覧です。ゲーム内で変更した設定はその場でエンジンに反映されますが、`config/user_settings.toml` へ書き出されるのは SAVE を押したときだけです。表示モード・解像度・モニターの変更では、APPLY の後に KEEP を押すと書き出されます（その時点で未保存のほかのライブ設定も一緒に保存されます）。`user_settings.toml` は `config.toml` より優先される自動生成のオーバーレイで、手で編集するものではありません。

```toml
[network]
mode        = "mock"      # "mock" | "local" | "remote"
map         = "yard"      # resource/maps/<name>。サーバーの --map と一致させること
server_port = 7777
local_host  = "127.0.0.1"
remote_host = "127.0.0.1"

[client]
# 旧来のウィンドウサイズ。[display].width/height が 0 より大きい場合はそちらが優先されます。
window_width  = 1920
window_height = 1080

[input]
# マウス操作。即時反映されます。
sensitivity = 0.002    # マウス入力 1 カウントあたりの回転角（ラジアン）
invert_y    = true     # 垂直方向の視点移動を反転

[display]
# mode / width / height / monitor_index は設定画面の APPLY で適用され、15 秒以内に
# 確定しなければ自動で元に戻ります（黒画面になるモードでも復帰できます）。
# KEEP で確定して保存されます。vsync / max_fps は即時反映です。
mode          = "windowed"   # "windowed" | "borderless" | "exclusive"
width         = 1920         # 0 = ネイティブ / 自動
height        = 1080
aspect_ratio  = "all"        # UI 側のフィルタのみ: "all" | "16:9" | "16:10" | "21:9" | "4:3"
monitor_index = 0            # DXGI 出力インデックス（0 = プライマリ）
vsync         = true
max_fps       = 0            # フレーム上限、0 = 無制限

[weapon]
reticle_scale = 2.5          # レッドドットの表示倍率（即時反映）

[log]
enabled = false
root    = "logs"

[debug]
# 起動シーン: "game" | "title" | "ui_test" | "editor"
#   title   : Ultralight のタイトルメニュー（PLAY / SETTINGS / QUIT）
#   game    : そのままゲームプレイへ
#   ui_test : UI 開発用サンドボックス（ゲームプレイ・3D なし、入力はすべて UI へ）
#   editor  : レベルエディタ（Debug ビルド限定）
start_scene = "title"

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
| `mock` | インプロセスの本物の `GameServer`。オフラインでもそのまま遊べます | 不要 |
| `local` | ENet UDP で `local_host` に接続 | 要（ローカル） |
| `remote` | ENet UDP で `remote_host` に接続 | 要（リモート） |

`local` / `remote` では ENet ホストは起動時に初期化されますが、**接続はしません**。
サーバーのマッチルームに参加するのはタイトルの PLAY、リザルトの NEXT MATCH を
押したときだけで、ゲームを抜ければ枠を解放します。サーバーは接続ピア数ではなく
参加済みプレイヤー数を数えるため、タイトル画面にいるだけのクライアントが枠を占有したり、
マッチ開始に必要な人数に数えられたりすることはありません。参加は短いハンドシェイク
（接続 → サーバーの `MAP_INFO` と当たり判定チェックサムを照合 → `JOIN_REQUEST` →
サーバーからの最初のスナップショット）で、ハンドシェイクが決着するまでローディング画面を
表示したまま待ちます。そのため、参加に成功した場合のゲームプレイ最初のフレームには
サーバー権威のワールド状態が揃っています。5 秒以内にハンドシェイクが完了しなければ中断され、
クライアントは切断状態のままローディング画面が解除されてゲームシーンに入ります
（サーバーセッションはありません）。再試行するにはポーズメニューからタイトルへ戻って
PLAY を押してください。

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
空のワールドではなく「Version mismatch. Update the client.」と表示されます。満員の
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
| `Enter` | タイトル: フォーカス中のメニュー項目を決定（未フォーカス時は PLAY） |
| `Esc` | ポーズ中: 再開 ／ 設定画面: 戻る（タイトル / ポーズのどちらから開いた場合も） |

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
LICENSE                    # このプロジェクトのコードの MIT ライセンス
THIRD_PARTY_NOTICES.md     # サードパーティのライセンス文と告知
licenses/
└── ultralight/            # Ultralight のライセンスファイル: LICENSE.txt, EULA.txt, NOTICES.md, NOTICES.txt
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
├── fallback/              # ライセンス素材がないときの代替素材（「素材」参照）
├── game.pak               # 変換済みのライセンス素材（「素材」参照）
├── maps/                  # マップデータ（default.map, yard.map）
├── model/                 # このリポジトリが管理する公開モデル
├── shader/                # コンパイル済みシェーダー (.cso, ビルド時生成)
├── texture/               # このリポジトリが管理する公開テクスチャ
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
├── flood.js               # Debug 専用のフラッド負荷 / ストレステストパネル（DOM を自前で生成）
├── flood.css
├── dev/
│   ├── README.md          # ブラウザでの UI 開発フロー
│   ├── README_CN.md
│   ├── README_JP.md
│   └── mock_bridge.js     # window.game.* のモック（dev.html からのみ読み込み）
├── fonts/                 # Saira, Share Tech Mono
└── pages/
    ├── title.{html,css,js}
    ├── settings.{html,css,js}
    ├── editor.{html,css,js}   # レベルエディタのオーバーレイ（Debug ビルド）
    └── game/
        ├── hud.{html,css,js}
        ├── pause.{html,css,js}
        └── result.{html,css,js}   # 試合終了時のリザルト画面
```

**Debug** ビルドでは `ui_src/` を直接読み込み、ファイル監視により再起動なしで編集を反映します（`.css` はその場でスタイルを再適用、`.html`/`.js` はページをリロードして現在のゲームステートに対応するページへ戻ります）。**Release** ビルドでは `resource/ui/` にミラーされたコピーを読み込み、ブラウザ専用の `dev.html`・`dev/` と Debug 専用の `flood.js`・`flood.css` は含まれません。`dev.html` が C++ ブリッジの代わりを務めるので、UI をブラウザだけで開発することもできます（`ui_src/dev/README_JP.md` を参照）。

## テスト

**ネットコード。** `Game/tests/test_net_*.cpp` はゲームと同じ Release コード生成フラグ
（`cl_common.props`）で 1 つのスクリプトがビルドして実行します:

```
powershell -File tools/run_net_tests.ps1
```

テストはティックごとのコマンドビルダー（`test_net_command_builder.cpp`）、参加・死亡・
リスポーン・マッチリセットのエッジ（`test_net_life_edges.cpp`）、ローカル予測とクロック
再同期（`test_net_local_prediction.cpp`）、リモートプレイヤーのタイムライン
（`test_net_remote_timeline.cpp`）、そして本物の `GameServer` とボットを相手にした
ヘッドレスのモックセッション（`test_net_mock_session.cpp`）を検証します。追加の翻訳単位が
必要なテストは 1 行目に `// net-test-sources: ...` として列挙します（ヘッダーのみのテストには
ありません）。スクリプトは `vswhere` で Visual Studio のツールセットを探し（見つからない
場合は VS 2022 Build Tools のパスにフォールバック）、バイナリを `x64\nettests\` に書き出します。

**その他。** `Game/tests/` のほかのプログラムは、マップ I/O と生成済み `yard.map` の不変条件、
デカール、パーティクル、レイキャスト、動的クロスヘアの隙間、音表とスナップショット差分に
よるイベント導出、`TRIGGERON_NO_MOUSE` の扱い、エディタのマップ往復変換・レイピッキング・
入力ルーティング、素材パックリーダー（`test_asset_files.cpp`。`tools/test_asset_files.py`
からビルド・実行）を検証します。これらは意図的に `TriggerOn.vcxproj` に含めておらず、
各ファイルが独自の `main` を持ち、VS 開発者プロンプトから `cl` で直接ビルドします。

```
cl /nologo /std:c++17 /EHsc /W4 /DPARTICLE_TEST_BUILD /I . /I Graphics Game\tests\test_particle.cpp Graphics\particle.cpp /Fe:_test_particle.exe
_test_particle.exe
```

各テストの正確なコマンドラインは、それぞれのファイル冒頭のコメントにあります。`test_audio_catalog` は `config/audio_catalog.toml` に書かれた WAV ファイルがすべて `resource/audio/` にあることを前提とするため、ライセンス付き素材のないチェックアウトでは失敗します（[素材](#素材)を参照）。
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

素材パイプラインの Python テストは `tools/test_build_pak.py`、`tools/test_asset_files.py`、
`tools/test_cook_audio.py`、`tools/test_cook_texture.py` です。Python 3.10 以降と Pillow で
実行し、小さな C++ ハーネスをコンパイルするテストでは x64 開発者用コマンドプロンプトの
`cl` も必要です。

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
tools/          取得スクリプト、素材パック / 変換ツール、テクスチャ・マップ・FBX の生成と調査ツール、コンバータ、テスト
ThirdParty/     ENet, ASSIMP, miniaudio, toml++, Ultralight
```

## クレジット

このプロジェクトで使用しているサードパーティ素材・ライブラリ:

- **Low Poly Shooter Pack**（Unity Asset Store）: キャラクター / 武器モデル、環境プロップ、音声素材（このリポジトリには含まない。「素材」参照）。`game.pak` にはコース教材として提供された空モデルと 2 枚のテクスチャも含まれ、1 枚のテクスチャは生成した代替素材に置き換えています。
- **Saira** / **Share Tech Mono**（Google Fonts, SIL OFL 1.1）: `ui_src/fonts/` の UI 用書体
- **miniaudio**: オーディオ再生バックエンド（パブリックドメイン / MIT-0）
- **ENet**: 信頼性のある UDP ネットワーキング
- **Assimp**: モデルインポート
- **toml++**: 設定ファイルのパース
- **Ultralight**: HTML/CSS による UI 描画
- **DirectXTK**（Microsoft, MIT）: `WICTextureLoader11` による画像の D3D11 テクスチャ読み込み（`Graphics/`）と、`Core/` に DirectXTK から移植したキーボード / マウスモジュール
- **DirectXMath**（Microsoft, MIT）: Windows SDK のヘッダーオンリー SIMD 数学ライブラリ。実行ファイルに組み込み

サードパーティのライセンス文は `THIRD_PARTY_NOTICES.md` にあり、Ultralight のライセンスファイル（`LICENSE.txt`・`EULA.txt`・`NOTICES.md`、および Ultralight ライセンス 4.4 条に合わせて `NOTICES.md` をコピーした `NOTICES.txt`）は各リリースの `licenses/ultralight/` に同梱されます。

## ライセンス

このプロジェクト独自のコードは MIT ライセンスです（`LICENSE` を参照）。サードパーティのコンポーネントとリリースパックに含まれるライセンス素材は、それぞれ固有のライセンスの下に置かれます（`THIRD_PARTY_NOTICES.md` を参照）。
