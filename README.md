# Resolume Slides (Windows & macOS — FFGL 2.1+)

Plugin **Source FFGL 2.1+** multiplataforma (Windows `.dll` e macOS `.bundle` Universal Apple Silicon + Intel) para apresentar **PDFs e imagens** diretamente no **Resolume Arena / Avenue 7**, com transições suaves na GPU e controle de Blackout.

## Recursos

- **100% multiplataforma:** mesmo código C++17 + OpenGL 4.1 Core para **Windows (x64 `.dll`)** e **macOS Universal (`arm64` + `x86_64` `.bundle`)**.
- **Importação direta de PowerPoint (`.pptx`/`.ppt`):** conversão automática nos bastidores usando **Microsoft PowerPoint** ou **LibreOffice** (Windows) e **LibreOffice**, **Keynote** ou **PowerPoint** (macOS), renderizando os slides via PDF.js offline.
- **PDF offline no painel web:** renderização de páginas PDF via **PDF.js embutido no próprio plugin** (funciona em shows mesmo sem internet) + suporte a PNG, JPG, WebP e BMP.
- **Captura Global do Passador (ON/OFF):** botão no painel web e parâmetro **`Global Clicker`** no Resolume para o passador USB (`PageDown/→`, `PageUp/←`, `B/.`) funcionar mesmo quando o painel web não está em foco. *(No macOS, autorize o Resolume em `Ajustes do Sistema → Privacidade e Segurança → Monitoramento de Entrada / Acessibilidade`.)*
- **Carregamento direto por pasta:** também aceita colar o caminho de uma pasta local de imagens direto no parâmetro `Folder Path` do Resolume.
- **Controle Remoto pelo Celular (`/celular` + QR Code offline + PIN):** clique em **📱 Celular** no painel para exibir o QR Code (100% offline) e o PIN de 4 dígitos; conecte qualquer celular/iPad na mesma rede Wi-Fi para controlar slides, abas e Blackout.
- **Várias Apresentações em Abas (Palestrantes):** crie abas separadas (*Palestrante 1*, *Palestrante 2*, *Patrocinadores*) e alterne entre elas em 1 clique.
- **Restauração Automática:** abas, slides, posição atual, transições e PIN são salvos automaticamente em cache local (`%LOCALAPPDATA%\ResolumeSlides` no Windows e `~/Library/Application Support/ResolumeSlides` no macOS) e restaurados ao reabrir o Resolume.
- **Transições suaves na GPU:**
  - `Cut` (corte seco)
  - `Crossfade`
  - `Slide Left` / `Slide Right`
  - `Zoom Fade`
  - `Dip to Black`
  - `Push Up` / `Push Down`
- **Enquadramento:** `Fit (Letterbox)`, `Fill (Crop)` e `Stretch`.
- **Blackout suave:** botão mapeável por MIDI/OSC/Teclado no Resolume ou tecla `B` no painel web.
- **Suporte a passador de slides (clicker USB):** `→`, `←`, `PageDown`, `PageUp`, `Espaço`, `Home` e `B`.

---

## Como gerar o `.dll` (Windows) e o `.bundle` (macOS) automaticamente na nuvem (GitHub Actions)

Você **não precisa de Mac** nem de compilador instalado no seu Windows:

1. Crie um repositório no [GitHub](https://github.com/new) (pode ser público ou privado).
2. Envie todo o conteúdo desta pasta `ResolumeSlides` para o repositório.
3. Abra a aba **Actions** do repositório no GitHub e execute o workflow **Build Resolume Slides (Windows & macOS)** (ou ele já rodará automaticamente após o push na branch `main`).
4. Quando os dois jobs ficarem verdes, role até **Artifacts** e baixe:
   - **`ResolumeSlides-Windows-x64`** → contém `ResolumeSlides.dll`
   - **`ResolumeSlides-macOS-Universal`** → contém `ResolumeSlides.bundle` (Apple Silicon M1–M4 + Intel, já assinado ad-hoc)

---

## Como instalar no Resolume Arena / Avenue 7

### Windows
1. Copie `ResolumeSlides.dll` para a pasta de plugins FFGL do Resolume (por padrão):
   `Documentos\Resolume Arena\Extra Effects\`
   *(ou adicione qualquer pasta em `Preferences → Video → FFGL Plugin Directories`)*.
2. Reinicie o Resolume.
3. Em **Sources**, procure por **Resolume Slides** e arraste para um clip.

### macOS (Apple Silicon M1–M4 e Intel)
1. Extraia o ZIP `ResolumeSlides-macOS-Universal.zip` para obter `ResolumeSlides.bundle`.
2. Copie `ResolumeSlides.bundle` para:
   `~/Documents/Resolume Arena/Extra Effects/`
3. Caso o macOS bloqueie por quarentena de download (Gatekeeper), rode no Terminal uma única vez:
   ```bash
   xattr -cr ~/Documents/Resolume\ Arena/Extra\ Effects/ResolumeSlides.bundle
   ```
4. Reinicie o Resolume. Em **Sources**, arraste **Resolume Slides** para um clip.

---

## Como usar no Resolume

1. Arraste o Source **Resolume Slides** para um clip e dispare o clip.
2. Clique no botão **`Open Panel`** nos parâmetros do clip — o painel web abrirá automaticamente no navegador (`http://127.0.0.1:9876/`).
3. Arraste um arquivo **PDF** ou **imagens** para o painel (ou cole o caminho de uma pasta de imagens em `Folder Path`).
4. Controle os slides pelo painel web, passador USB, ou mapeando **Next Slide / Prev Slide / Blackout** por MIDI/OSC diretamente no Resolume.

---

## Compilação local (opcional)

### macOS (com Xcode Command Line Tools e CMake)
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="arm64;x86_64"
cmake --build build --config Release --parallel
codesign --force --deep --sign - build/ResolumeSlides.bundle
```

### Windows (com Visual Studio 2022, CMake e vcpkg)
```powershell
vcpkg install glew:x64-windows-static-md
cmake -B build -A x64 `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_INSTALLATION_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows-static-md `
  -DGLEW_USE_STATIC_LIBS=ON
cmake --build build --config Release --parallel
```
