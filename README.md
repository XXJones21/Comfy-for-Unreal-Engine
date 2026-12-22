<div align="center">

<h1>
  <img src="Resources/Icons/Readme/Comfy.png" width="56" height="56" alt=""><br>
  Comfy for Unreal
</h1>

<p>
  <strong>Turn a prompt or a photo into an editable PBR material with Comfy Tatami.</strong><br>
  Run ComfyUI workflows for textures, meshes, music and sound effects inside Unreal Editor.
</p>

<p>
  <a href="https://github.com/XXJones21/Comfy-for-Unreal-Engine/releases/tag/v0.3.0"><img src="Resources/Icons/Readme/Release.svg" alt="Unreal Engine 5.9 · v0.3.0 preview"></a>
  <a href="https://github.com/XXJones21/Comfy-for-Unreal-Engine/releases/download/v0.3.0/ComfyUnreal-0.3.0-UE5.9-Win64.zip"><img src="Resources/Icons/Readme/Windows.svg" alt="Download for Windows x64"></a>
  <a href="https://github.com/XXJones21/Comfy-for-Unreal-Engine/releases/download/v0.3.0/ComfyUnreal-0.3.0-UE5.9-Mac-arm64-Notarized.zip"><img src="Resources/Icons/Readme/Mac.svg" alt="Download for Mac with Apple Silicon"></a>
</p>

[Install](#install) · [Backends](#choose-a-backend) · [Comfy Tatami](#create-a-material-with-comfy-tatami) · [Blueprints](#blueprints) · [Unreal Canvas](docs/UNREAL_CANVAS.md) · [Studio guide](docs/user/get-started.mdx)

</div>

![Comfy Studio Home in Unreal Editor with Text to Material, Image to Material and six more starter workflows](docs/screenshots/studio-home-ue59.png)

## Install

1. Download the **Windows x64** or **notarized Apple Silicon** ZIP from the [0.3.0 release](https://github.com/XXJones21/Comfy-for-Unreal-Engine/releases/tag/v0.3.0). Both target Unreal Editor **5.9.0** (build `61469031`).
2. Close Unreal. If you're upgrading, move the old plugin folder outside the project. Extract the ZIP and copy the whole `ComfyUnreal` folder into `YourProject/Plugins/`. Create `Plugins` if needed.
3. Open the project. Go to **Edit → Plugins** and enable **Comfy for Unreal**. Restart the editor, then click **Comfy** in the toolbar.

Choose a [backend](#choose-a-backend) to generate content. If Unreal reports a version mismatch, see the [Windows](docs/DEVELOPMENT.md#build-from-source) or [Mac](docs/MACOS.md) build guide.

## Choose a backend

| Service | Connect in Comfy Studio |
| --- | --- |
| **Comfy Router** | For Tatami and other single-model calls, [save a Comfy API key](docs/user/get-started.mdx#comfy-cloud-with-a-comfy-api-key) in **Editor Preferences → Plugins → Comfy**. Select **Comfy Router**. |
| **Comfy Cloud** | Click **Log in** and sign in through Studio on Windows or [your browser on Mac](docs/MACOS.md#sign-in-on-mac). Choose **Back to Studio**, then select **Comfy Cloud**. |
| **Local ComfyUI** | Start Comfy Desktop or Portable. Select **Desktop** and click **Check** or **Retry**. |
| **Serverless ComfyUI** | [Add a backend profile](docs/INTEGRATIONS.md#choose-a-profile) with your deployment URL and API key. |

**Before a paid run**, check the workspace and billing source in **Connections**. An API key can use a different workspace from your browser login. You can also [set credit limits](docs/user/get-started.mdx#check-costs-before-running).

**Sharing your screen?** Sign in and choose your workspace first, then enable [Streamer Mode](docs/user/get-started.mdx#share-your-screen). Live prompts and previews stay visible.

## Create a material with Comfy Tatami

Tatami generates five maps for an Unreal material instance. On **Home**, choose **Open in Run** on either card to open **Texture Generator**.

- **Text to Material** creates a source texture from a prompt. Try the cobblestones below.
- **Image to Material** starts with your own surface. Drop in a top-down image, or select a texture in the Content Browser and click **Use selection**.

```text
Seamless tileable texture, flat top-down orthographic view of an old cobblestone street,
irregular rounded granite stones in cool slate gray and warm taupe,
laid in gently curving rows with narrow recessed sand-filled joints,
small patches of moss between stones, worn smooth tops,
chipped edges and fine mineral flecks, even soft lighting,
no vignette, no perspective, photorealistic, highly detailed.
```

**Comfy Router** sets the model and resolution and returns all five maps. In Image mode, **Make material** uploads the image to Comfy **before** you confirm the quote.

On **Comfy Cloud or Desktop**, start with **MiniMax H3 Image** at **2K** for the text example. Leave **Seamless** and all five maps on.

<details>
<summary><strong>Running locally? Get the Tatami models</strong></summary>

Download the [Comfy Tatami files from Hugging Face](https://huggingface.co/Comfy-Org/Comfy-Tatami/tree/main). For Text to Material, also install [the files for your image model](docs/user/get-started.mdx#local-models-for-tatami). Cloud and Router users can skip these downloads.

</details>

### Preview and apply

1. Check the backend, click **Make material** and review any credit prompt.
2. Set **Repeat** to **2×** to inspect the seams. Select a map and toggle **Visible** to compare the surface with and without it.
3. Click **Show assets** and drag the material instance (`MI_…`) onto a mesh. If you turned off automatic import, click **Import** first.

![Texture Generator showing cobblestones tiled twice on a cylinder, with the five Tatami maps and source texture below](docs/screenshots/texture-generator-4k.png)

*A 4K Comfy Cloud result tiled twice on a cylinder. The strip shows base color, normal, height, roughness, ambient occlusion and the original texture.*

<details>
<summary><strong>Stones too glossy? Adjust the material in Unreal</strong></summary>

Open the material instance in the default destination, `/Game/Comfy/Generated`. Under **04 Roughness**, enable **RoughnessBias** and try `0.1` for a more matte finish. You can [adjust each map](docs/user/get-started.mdx#adjust-a-tatami-material-in-unreal) without generating it again.

![The cobblestones in Unreal's Material Instance Editor with Tiling set to 3 and RoughnessBias set to 0.1](docs/screenshots/material-instance.png)

</details>

## Blueprints

Use **Run Text to Material** in an Editor Utility Blueprint. Connect **On Completed** and **Job** to **Create Material from Job** to save the result in the Content Browser.

![Example Blueprint wiring from a Generate Cobblestone event through Run Text to Material to Create Material from Job](docs/screenshots/blueprint-tatami.png)

[Blueprint setup](docs/DEVELOPMENT.md#blueprints) · [Run Tatami in Unreal Canvas](docs/UNREAL_CANVAS.md#example-with-tatami) · [Python](docs/DEVELOPMENT.md#python) · [C++](docs/DEVELOPMENT.md#c-api) · [Unreal MCP](docs/DEVELOPMENT.md#unreal-mcp)

## Explore more

- **Workflows** · [Bring your own graph](docs/user/get-started.mdx#add-your-own-workflow) · [Eight starter workflows](docs/DEVELOPMENT.md#starter-workflows)
- **Tatami** · [How we converted both workflows](docs/TATAMI_WORKFLOWS.md) · [Text to Material JSON](Resources/Workflows/image_tatami_t2mat.json) · [Image to Material JSON](Resources/Workflows/image_tatami_i2mat.json)
- **Results** · [Resume a download](docs/user/get-started.mdx#recover-an-interrupted-job) · [Choose a mesh or audio format](docs/user/get-started.mdx#choose-a-mesh-or-audio-format) · [Replace materials or meshes](docs/user/get-started.mdx#replace-a-material-or-mesh)
- **Help** · [Accounts and API keys](docs/INTEGRATIONS.md#accounts-and-workspaces) · [Troubleshooting](docs/user/get-started.mdx#troubleshooting) · [License and acknowledgements](docs/DEVELOPMENT.md#license-and-acknowledgements)
