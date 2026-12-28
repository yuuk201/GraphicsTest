# SSSDemo

学習用の最小構成のスクリーンスペース・サブサーフェススキャタリング（Separable Burley）です。
エンジン本体は変更せず、`FSceneViewExtensionBase::SubscribeToPostProcessingPass` で
ポストプロセスの BeforeDOF の位置に差し込み、3段階の Compute Shader を実行します。

```
SceneColor + GBuffer
  │
  ├─ SSSDemo::Setup            照度 = SceneColor ÷ BaseColor、A = 線形深度（cm）
  ├─ SSSDemo::BlurHorizontal   Burley プロファイル r·R(r) の重みで横方向にブラー
  ├─ SSSDemo::BlurVertical     同じく縦方向
  └─ SSSDemo::Recombine        照度 × BaseColor
```

## ファイル構成

| ファイル | 内容 |
|---|---|
| `SSSDemo.uplugin` | プラグインの定義。シェーダのマッピングを間に合わせるため LoadingPhase = PostConfigInit |
| `Source/SSSDemo/Private/SSSDemoModule.cpp` | シェーダフォルダの対応付け（`/Plugin/SSSDemo`）、ViewExtension の登録 |
| `Source/SSSDemo/Private/SSSDemoViewExtension.cpp` | コンソール変数、グローバルシェーダの定義、RDG のパス構築 |
| `Shaders/Private/SSSDemo.usf` | 3つの Compute Shader 本体 |

## 使い方

1. 対象のマテリアルを **Shading Model = Subsurface Profile** にします。
   Subsurface Profile アセットの割り当ては不要です（このデモはパラメータをコンソール変数から読みます）。
   SSS の強さはマテリアルの **Opacity** 入力で決まります。
2. エンジン側の SSS と重ならないように、エンジンの SSS を切ります: `r.SubsurfaceScattering 0`
3. `r.SSSDemo.Enable 0/1` と `r.SubsurfaceScattering 0/1` を切り替えて、エンジン版と見比べます。

## コンソール変数

| 変数 | 既定値 | 説明 |
|---|---|---|
| `r.SSSDemo.Enable` | 1 | 有効 / 無効 |
| `r.SSSDemo.DMFP.R/G/B` | 3.67 / 1.37 / 0.68 | Diffuse Mean Free Path（mm） |
| `r.SSSDemo.Scale` | 1.0 | DMFP 全体に掛ける倍率 |
| `r.SSSDemo.NumSamples` | 12 | 片側のサンプル数（合計 2N+1 タップ） |
| `r.SSSDemo.MaxRadiusPixels` | 64 | ブラー半径の上限（ピクセル） |
| `r.SSSDemo.Split` | 0 | 画面のこの割合より左を処理前、右を処理後で表示（例: 0.5） |
| `r.SSSDemo.Debug` | 0 | 中間データの表示。詳しくは下の「デバッグ表示」を参照 |

## デバッグ表示（`r.SSSDemo.Debug`）

最終的な SSS の画像ができるまでの**途中の結果**を、番号で切り替えて表示できます。
番号は処理の順番に対応しています。

```
GBuffer ─→ [1] マスク：どのピクセルを SSS 対象にするか
              ↓
SceneColor ÷ BaseColor ─→ [2] ブラー前の照度（Setup の結果）
              ↓
横ブラー → 縦ブラー ─→ [3] ブラー後の照度（Blur の結果）
              ↓
× BaseColor ─→ [0] 最終結果（Recombine の結果）
```

| 値 | 段階 | 表示内容 | 見るポイント |
|---|---|---|---|
| 0 | 完成 | 最終結果（既定値） | — |
| 1 | 対象の判定 | SSS 対象のピクセルを赤で表示（明るさ = Opacity）。それ以外は暗く表示 | SSS をかけたいメッシュだけが赤くなっているか |
| 2 | 下ごしらえ | ブラー前の照度（SceneColor ÷ BaseColor） | テクスチャの模様が消えて、陰影だけになっているか |
| 3 | ブラー後 | ブラー後の照度 | 2 より柔らかくなり、影の縁が赤くにじんでいるか |

見た目がおかしいときに、**どの段階で崩れているかを切り分ける**ために使います。

- 1 で対象が赤くならない → マテリアルの Shading Model が Subsurface Profile になっていない、または Opacity が 0
- 2 と 3 がほとんど同じ → にじみ半径が小さすぎる（`r.SSSDemo.Scale` を上げる、対象を実物大にする）
- 3 は良いのに 0 がおかしい → BaseColor の掛け戻し（Recombine）の問題

`r.SSSDemo.Split` と併用した場合、デバッグ表示は分割線の右側にだけ出ます。左側は常に元の画像のままです。

## エンジン版との対応

| このデモ | エンジン |
|---|---|
| `SetupCS` | `SetupIndirectCS` / `ReconstructLighting()`（`PostProcessSubsurface.usf`） |
| `BlurCS` | `SSSSBlurPS()`（`SeparableSSS.ush`）、`BurleyNormalizedSS()`（`SubsurfaceBurleyNormalized.ush`） |
| `RecombineCS` | `SubsurfaceRecombinePS()`（`PostProcessSubsurface.usf`） |
| `GetSearchLightScalingFactor()` | `GetSearchLightDiffuseScalingFactor()`（`BurleyNormalizedSSS.cpp`） |

## 既知の制限（次のステップの題材）

- **スペキュラもぼけてしまう**: SceneColor には拡散光とスペキュラが混ざっています。エンジンはライティングの
  段階で両者を分けています（チェッカーボード、または SceneColor.a に拡散光の輝度を入れる方式）。
  `ReconstructLighting()` を参照してください。
- **プロファイルは1種類だけ**: GBuffer のプロファイル ID（`CustomData.r`）は無視しています。複数のプロファイルに
  対応するには、エンジンの `SSProfiles` テクスチャのようなパラメータの表が必要です。
- **Separable は近似**: 放射状のプロファイルを横・縦の 1D ブラー2回で処理するため、厳密ではありません。
  Burley の重点サンプリング（エンジンの AFIS）に置き換えて比較すると、違いがよく分かります。
- **透過（Transmission）は未対応**: エンジンでは、逆光で透ける光はライティングの段階で計算しています。
  このデモの対象外です。
- **実行位置**: BeforeDOF で実行するため、半透明の合成より後になります（エンジンはライティングの直後に実行します）。
