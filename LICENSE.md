# Licensing

The [MIT License](#mit-license) below covers the original contributions of pakompom and other contributors to X3 Engine Reconstruction, to the extent each contributor has the right to license them. This applies throughout the repository, including to original work in files that also contain material from other sources.

## X3 and third-party material

This project reconstructs the engines of *X3: Terran Conflict*, *X3: Albion Prelude* and *X3: Farnham's Legacy* through reverse engineering. The MIT grant does not cover any rights Egosoft or other third parties hold in the games, their code, data, assets or trademarks. This includes any rights they hold in material reproduced in the reconstruction or in Story programs compiled from a game installation.

For Egosoft's terms and permission requests, see its [End User License Agreement](https://www.egosoft.com/eula_en.php) and [Fan Content Policy](https://www.egosoft.com/community/fanpolicy_en.php). Nothing here limits rights you already have under applicable law.

Third-party material and dependencies retain their own licenses and notices.

- The Windows reverb settings in [eax_rooms.hpp](src/audio/eax_rooms.hpp) match Creative's EAX 3.0 listener presets in [eax-util.h](https://github.com/SugaryHull/re3/blob/31dacfe8edb01ca2aae3069e7c777c4849cf5adc/src/audio/eax/eax-util.h#L37).
- The TrackIR signature strings in [win_head_tracking.cpp](src/video/win32/win_head_tracking.cpp) carry copyright notices for EyeControl Technologies.

## MIT License

Copyright (c) 2026 pakompom and X3 Engine Reconstruction contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
