# Comfy for Unreal

Turn a description or a photo into a material you can drag onto a mesh in Unreal Editor. **Comfy Studio** also runs ComfyUI workflows for textures, sound effects, music and 3D meshes.

**Unreal Engine 5.9 · Windows x64 · Apple Silicon**

> **0.3 preview** adds persistent Cloud sign-in, a masked project key and Tatami on Router. Before sharing your screen, turn on [Streamer Mode](docs/user/get-started.mdx#share-your-screen). The published 0.2.0 downloads predate these features.

![Comfy Studio Home with Text to Material, Image to Material and six more starter workflows](docs/screenshots/studio-home-ue59.png)

## Install

You'll need one [backend](#choose-a-backend) to generate content. Use **ComfyUI** (Comfy Desktop, Portable or a serverless deployment) or **Comfy Cloud** for workflows. For single-model generation only, you can also use **Comfy Router**.

1. Download the **Win64** or **notarized Mac** plugin ZIP from [Releases](https://github.com/XXJones21/Comfy-for-Unreal-Engine/releases/tag/v0.2.0). For a source build, see the [Windows](docs/DEVELOPMENT.md#build-from-source) or [Mac](docs/MACOS.md) guide.
2. Close Unreal and extract the ZIP. Copy the entire `ComfyUnreal` folder into your project's `Plugins` folder. Create `Plugins` if needed.
3. Check that the file is at `YourProject/Plugins/ComfyUnreal/ComfyUnreal.uplugin`. Open the project, enable **Comfy for Unreal** in **Edit → Plugins** and restart if prompted.
4. Click **Comfy** in the level editor toolbar to open Comfy Studio.

The Windows ZIP is built for UE 5.9 Win64, build `61469031`. If your editor reports a version mismatch or you downloaded GitHub's **Source code** archive, [build from source](docs/DEVELOPMENT.md#build-from-source).

## Choose a backend

- **Comfy Cloud** uses credits and skips the local model downloads. On Home, click **Log in**, sign in and choose **Back to Studio**. Then select **Comfy Cloud** in the sidebar.
- **ComfyUI on your computer** — Start ComfyUI with Comfy Desktop or Portable. Select **Desktop** in Studio and click **Check** or **Retry**.
- **Serverless ComfyUI** — [Set up a backend profile](docs/INTEGRATIONS.md#choose-a-profile) with your deployment URL and API key, then select it in Studio.
- **Comfy Router** runs individual models. In 0.3, open **Editor Preferences** or **Project Settings → Plugins → Comfy**, paste your key into **API Key**, and click **Save**. Both panels use the same private entry in Windows Credential Manager or macOS Keychain for this project. [Check which credential takes priority](docs/INTEGRATIONS.md#choose-a-profile).

## Create a material with Comfy Tatami

**Running locally?** Download the [Comfy Tatami files from Hugging Face](https://huggingface.co/Comfy-Org/Comfy-Tatami/tree/main). For Text to Material, you'll also need [the files for your text-to-image model](docs/user/get-started.mdx#local-models-for-tatami). Comfy Cloud and Router users can skip these downloads.

On **Home**, click **Open in Run** on the **Text to Material** card. For a workflow, choose **MiniMax H3 Image** at **2K**. On **Comfy Router** in 0.3, the model and resolution are preset. Try this prompt.

```text
Seamless tileable texture, flat top-down orthographic view of an old cobblestone street,
irregular rounded granite stones in cool slate gray and warm taupe,
laid in gently curving rows with narrow recessed sand-filled joints,
small patches of moss between stones, worn smooth tops,
chipped edges and fine mineral flecks, even soft lighting,
no vignette, no perspective, photorealistic, highly detailed.
```

**Already have a texture?** Switch to **Image** in the same form. Drop in a top-down image, or select a texture in the Content Browser and click **Use selection**.

Leave **Seamless** and all five maps on. Router includes them automatically and uploads your image to Comfy in Image mode. Check the selected service at the bottom of the form, then click **Make material**.

When the preview appears, set **Repeat** to **2×** to check the seams. Click **Show assets** and drag the material instance (`MI_…`) onto a mesh. With the default settings, you'll find it in `/Game/Comfy/Generated`.

![Texture Generator showing a 4K cobblestone material tiled twice on a cylinder](docs/screenshots/texture-generator-4k.png)

*This saved 4K result came from Comfy Cloud. Desktop is selected for the next run.*

**Stones look too glossy?** Open the new material instance, enable **RoughnessBias** and try `0.1`. You can [tune the individual maps](docs/user/get-started.mdx#adjust-a-tatami-material-in-unreal) without generating them again.

## Working with a result in 0.3

- **Missing a download?** Open **Jobs** and choose [Resume](docs/user/get-started.mdx#recover-an-interrupted-job) to check the original request. You can also export a credit report from this menu.
- **Getting a thumbnail instead of a mesh?** [Choose the format](docs/user/get-started.mdx#choose-a-mesh-or-audio-format) you want. Studio prefers GLB and gives each imported variation its own name.
- **Trying a material on several meshes?** [Review the slots](docs/user/get-started.mdx#replace-a-material-or-mesh) before applying it. Revert skips slots you changed afterward.

## Explore more

- [Studio guide](docs/user/get-started.mdx) and [troubleshooting](docs/user/get-started.mdx#troubleshooting)
- [Bring your own ComfyUI workflow](docs/user/get-started.mdx#add-your-own-workflow)
- [How we converted Tatami for Unreal](docs/TATAMI_WORKFLOWS.md) · [Text to Material JSON](Resources/Workflows/image_tatami_t2mat.json) · [Image to Material JSON](Resources/Workflows/image_tatami_i2mat.json)
- [Connect Unreal Canvas](docs/UNREAL_CANVAS.md)
- [Blueprints, Python, C++ and Unreal MCP](docs/DEVELOPMENT.md)
- [API keys, workspaces and credit controls](docs/INTEGRATIONS.md#choose-a-profile)

[License and acknowledgements](docs/DEVELOPMENT.md#license-and-acknowledgements)
