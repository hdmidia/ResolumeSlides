#include "PptxConverter.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace fs = std::filesystem;

namespace rslides {

namespace {

struct TempDirGuard {
    fs::path dir;
    ~TempDirGuard() {
        if (!dir.empty()) {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    }
};

std::string sanitizeExtension(const std::string& filename) {
    fs::path p = fs::u8path(filename);
    std::string ext = p.extension().u8string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    if (ext == ".ppt" || ext == ".pptx" || ext == ".ppsx" || ext == ".pps" || ext == ".odp") {
        return ext;
    }
    return ".pptx";
}

bool readFileAll(const fs::path& path, std::vector<uint8_t>& out) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    const std::streamsize sz = ifs.tellg();
    if (sz <= 0) return false;
    out.resize(static_cast<size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    return static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), sz));
}

bool writeFileAll(const fs::path& path, const uint8_t* data, size_t size) {
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) return false;
    ofs.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
    return static_cast<bool>(ofs);
}

#if defined(_WIN32)

bool runProcessWindows(const std::wstring& commandLine, DWORD timeoutMs) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;

    PROCESS_INFORMATION pi{};
    std::wstring mutableCmd = commandLine;

    const BOOL created = CreateProcessW(
        nullptr,
        mutableCmd.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi);

    if (!created) {
        return false;
    }

    const DWORD waitRes = WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD exitCode = 1;
    if (waitRes == WAIT_OBJECT_0) {
        GetExitCodeProcess(pi.hProcess, &exitCode);
    } else {
        TerminateProcess(pi.hProcess, 1);
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (waitRes == WAIT_OBJECT_0 && exitCode == 0);
}

bool tryPowerPointWindows(const fs::path& inputPptx, const fs::path& outputPdf, const fs::path& tempDir) {
    const fs::path scriptPath = tempDir / "convert_ppt.ps1";
    const std::string psScript = R"ps(
param([string]$InputFile, [string]$OutputPdf)
$ErrorActionPreference = 'Stop'
$ppt = $null
$pres = $null
$openedNew = $false
try {
    try {
        $ppt = [Runtime.InteropServices.Marshal]::GetActiveObject('PowerPoint.Application')
    } catch {
        $ppt = New-Object -ComObject PowerPoint.Application
        $openedNew = $true
    }
    # Open(FileName, ReadOnly=msoTrue(-1), Untitled=msoFalse(0), WithWindow=msoFalse(0))
    $pres = $ppt.Presentations.Open($InputFile, -1, 0, 0)
    # ppFixedFormatTypePDF = 2
    $pres.ExportAsFixedFormat($OutputPdf, 2)
} finally {
    if ($pres -ne $null) {
        try { $pres.Close() } catch {}
        [void][Runtime.InteropServices.Marshal]::ReleaseComObject($pres)
    }
    if ($ppt -ne $null) {
        if ($openedNew) {
            try { $ppt.Quit() } catch {}
        }
        [void][Runtime.InteropServices.Marshal]::ReleaseComObject($ppt)
    }
}
if (-not (Test-Path -LiteralPath $OutputPdf)) { exit 2 }
exit 0
)ps";

    if (!writeFileAll(scriptPath, reinterpret_cast<const uint8_t*>(psScript.data()), psScript.size())) {
        return false;
    }

    std::wstring cmd =
        L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"" +
        scriptPath.wstring() + L"\" -InputFile \"" + inputPptx.wstring() +
        L"\" -OutputPdf \"" + outputPdf.wstring() + L"\"";

    runProcessWindows(cmd, 120000);
    std::error_code ec;
    return fs::is_regular_file(outputPdf, ec) && fs::file_size(outputPdf, ec) > 0;
}

std::wstring findLibreOfficeWindows() {
    const std::vector<fs::path> candidates = {
        fs::path(L"C:\\Program Files\\LibreOffice\\program\\soffice.exe"),
        fs::path(L"C:\\Program Files (x86)\\LibreOffice\\program\\soffice.exe")
    };
    std::error_code ec;
    for (const auto& c : candidates) {
        if (fs::is_regular_file(c, ec)) {
            return c.wstring();
        }
    }
    wchar_t found[MAX_PATH] = {};
    if (SearchPathW(nullptr, L"soffice.exe", nullptr, MAX_PATH, found, nullptr) > 0) {
        return std::wstring(found);
    }
    return {};
}

bool tryLibreOfficeWindows(const fs::path& inputPptx, const fs::path& outputPdf, const fs::path& tempDir) {
    const std::wstring soffice = findLibreOfficeWindows();
    if (soffice.empty()) return false;

    const fs::path profileDir = tempDir / "lo_profile";
    std::wstring profileUrl = L"file:///";
    std::wstring pStr = profileDir.wstring();
    std::replace(pStr.begin(), pStr.end(), L'\\', L'/');
    profileUrl += pStr;

    std::wstring cmd =
        L"\"" + soffice + L"\" \"-env:UserInstallation=" + profileUrl +
        L"\" --headless --norestore --convert-to pdf --outdir \"" +
        tempDir.wstring() + L"\" \"" + inputPptx.wstring() + L"\"";

    runProcessWindows(cmd, 120000);

    std::error_code ec;
    const fs::path generated = tempDir / (inputPptx.stem().wstring() + L".pdf");
    if (fs::is_regular_file(generated, ec) && fs::file_size(generated, ec) > 0) {
        if (generated != outputPdf) {
            fs::rename(generated, outputPdf, ec);
        }
        return fs::is_regular_file(outputPdf, ec) && fs::file_size(outputPdf, ec) > 0;
    }
    return false;
}

#elif defined(__APPLE__)

bool runProcessPosix(const std::string& exe, const std::vector<std::string>& args) {
    std::vector<char*> argv;
    argv.reserve(args.size() + 2);
    std::string exeCopy = exe;
    std::vector<std::string> argCopies = args;
    argv.push_back(exeCopy.data());
    for (auto& s : argCopies) {
        argv.push_back(s.data());
    }
    argv.push_back(nullptr);

    pid_t pid = 0;
    if (posix_spawn(&pid, exe.c_str(), nullptr, nullptr, argv.data(), environ) != 0) {
        return false;
    }

    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::string findLibreOfficeMac() {
    const std::vector<std::string> candidates = {
        "/Applications/LibreOffice.app/Contents/MacOS/soffice",
        "/opt/homebrew/bin/soffice",
        "/usr/local/bin/soffice"
    };
    std::error_code ec;
    for (const auto& c : candidates) {
        if (fs::is_regular_file(c, ec)) {
            return c;
        }
    }
    return {};
}

bool tryLibreOfficeMac(const fs::path& inputPptx, const fs::path& outputPdf, const fs::path& tempDir) {
    const std::string soffice = findLibreOfficeMac();
    if (soffice.empty()) return false;

    const std::string profileArg = "-env:UserInstallation=file://" + (tempDir / "lo_profile").string();
    runProcessPosix(soffice, {
        profileArg,
        "--headless",
        "--norestore",
        "--convert-to", "pdf",
        "--outdir", tempDir.string(),
        inputPptx.string()
    });

    std::error_code ec;
    const fs::path generated = tempDir / (inputPptx.stem().string() + ".pdf");
    if (fs::is_regular_file(generated, ec) && fs::file_size(generated, ec) > 0) {
        if (generated != outputPdf) {
            fs::rename(generated, outputPdf, ec);
        }
        return fs::is_regular_file(outputPdf, ec) && fs::file_size(outputPdf, ec) > 0;
    }
    return false;
}

bool tryKeynoteMac(const fs::path& inputPptx, const fs::path& outputPdf, const fs::path& tempDir) {
    std::error_code ec;
    if (!fs::exists("/Applications/Keynote.app", ec)) {
        return false;
    }

    const fs::path scriptPath = tempDir / "convert_keynote.applescript";
    const std::string script = R"as(
on run argv
    set inPath to item 1 of argv
    set outPath to item 2 of argv
    set inFile to POSIX file inPath
    set outFile to POSIX file outPath
    tell application "Keynote"
        set theDoc to open inFile
        export theDoc to outFile as PDF with properties {PDF image quality:Best}
        close theDoc saving no
    end tell
end run
)as";

    if (!writeFileAll(scriptPath, reinterpret_cast<const uint8_t*>(script.data()), script.size())) {
        return false;
    }

    runProcessPosix("/usr/bin/osascript", {
        scriptPath.string(),
        inputPptx.string(),
        outputPdf.string()
    });

    return fs::is_regular_file(outputPdf, ec) && fs::file_size(outputPdf, ec) > 0;
}

bool tryPowerPointMac(const fs::path& inputPptx, const fs::path& outputPdf, const fs::path& tempDir) {
    std::error_code ec;
    if (!fs::exists("/Applications/Microsoft PowerPoint.app", ec)) {
        return false;
    }

    const fs::path scriptPath = tempDir / "convert_ppt_mac.applescript";
    const std::string script = R"as(
on run argv
    set inPath to item 1 of argv
    set outPath to item 2 of argv
    tell application "Microsoft PowerPoint"
        open POSIX file inPath
        set thePres to active presentation
        save thePres in POSIX file outPath as save as PDF
        close thePres saving no
    end tell
end run
)as";

    if (!writeFileAll(scriptPath, reinterpret_cast<const uint8_t*>(script.data()), script.size())) {
        return false;
    }

    runProcessPosix("/usr/bin/osascript", {
        scriptPath.string(),
        inputPptx.string(),
        outputPdf.string()
    });

    return fs::is_regular_file(outputPdf, ec) && fs::file_size(outputPdf, ec) > 0;
}

#endif

} // namespace

PptxConversionResult convertPptxBytesToPdf(const uint8_t* data,
                                           size_t size,
                                           const std::string& originalFilename) {
    PptxConversionResult result;
    if (!data || size == 0) {
        result.error = "Arquivo PPTX vazio.";
        return result;
    }

    static std::atomic<uint64_t> counter{1};
    const auto nowTicks = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::string folderName = "resolume_slides_pptx_" +
                                   std::to_string(nowTicks) + "_" +
                                   std::to_string(counter.fetch_add(1));

    TempDirGuard guard;
    std::error_code ec;
    guard.dir = fs::temp_directory_path(ec) / folderName;
    if (ec || !fs::create_directories(guard.dir, ec)) {
        result.error = "Nao foi possivel criar pasta temporaria para conversao.";
        return result;
    }

    const std::string ext = sanitizeExtension(originalFilename);
    const fs::path inputFile = guard.dir / ("presentation" + ext);
    const fs::path outputPdf = guard.dir / "presentation.pdf";

    if (!writeFileAll(inputFile, data, size)) {
        result.error = "Falha ao gravar arquivo PPTX temporario.";
        return result;
    }

#if defined(_WIN32)
    if (tryPowerPointWindows(inputFile, outputPdf, guard.dir)) {
        result.method = "powerpoint";
    } else if (tryLibreOfficeWindows(inputFile, outputPdf, guard.dir)) {
        result.method = "libreoffice";
    } else {
        result.error =
            "Nao encontrei Microsoft PowerPoint nem LibreOffice instalados neste Windows para converter o .pptx. "
            "Instale o LibreOffice (gratis) ou exporte a apresentacao como PDF.";
        return result;
    }
#elif defined(__APPLE__)
    if (tryLibreOfficeMac(inputFile, outputPdf, guard.dir)) {
        result.method = "libreoffice";
    } else if (tryKeynoteMac(inputFile, outputPdf, guard.dir)) {
        result.method = "keynote";
    } else if (tryPowerPointMac(inputFile, outputPdf, guard.dir)) {
        result.method = "powerpoint";
    } else {
        result.error =
            "Nao encontrei LibreOffice, Keynote nem PowerPoint disponiveis para converter o .pptx no macOS "
            "(ou a permissao de Automacao foi negada). Instale o LibreOffice (gratis) ou exporte como PDF.";
        return result;
    }
#else
    result.error = "Conversao de PPTX nao suportada nesta plataforma. Exporte como PDF.";
    return result;
#endif

    if (!readFileAll(outputPdf, result.pdfBytes)) {
        result.error = "A conversao terminou mas o PDF gerado nao pôde ser lido.";
        return result;
    }

    result.ok = true;
    return result;
}

} // namespace rslides
