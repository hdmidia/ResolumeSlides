#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace rslides {

struct PptxConversionResult {
    bool ok = false;
    std::vector<uint8_t> pdfBytes;
    std::string method; // "powerpoint", "keynote", "libreoffice"
    std::string error;
};

// Converts an in-memory .pptx/.ppt file to PDF bytes using installed local tools:
// - Windows: Microsoft PowerPoint (COM via PowerShell) -> fallback LibreOffice
// - macOS:   LibreOffice -> fallback Keynote (AppleScript) -> fallback PowerPoint (AppleScript)
PptxConversionResult convertPptxBytesToPdf(const uint8_t* data,
                                           size_t size,
                                           const std::string& originalFilename);

} // namespace rslides
