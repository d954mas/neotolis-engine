---
title: Anti-aliasing Showcase
description: The reference anti-aliasing recipe — Off, FXAA and MSAA with a render scale — over game-owned scene targets.
---

Pick Off, FXAA or MSAA 2x/4x/8x and a render scale from 50 to 100 %. The scene renders into targets the game owns, MSAA resolves at the end of its pass, and `nt_postfx_fxaa` draws straight into the window pass at full scale.
