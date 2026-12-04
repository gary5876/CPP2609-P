#include <memory>

#include "PdfFile.h"
#include "PdfText.h"
#include "Readers.h"
#include "Utf.h"

namespace hanseek {

Document PdfReader::parse(const std::filesystem::path& file, std::vector<unsigned char> bytes) const {
    PdfFile pdf(std::move(bytes));
    Document doc;
    doc.path = pathToUtf8(file);
    doc.format = format();
    PdfPageText::FontCache fonts;
    std::uint32_t number = 0;
    std::vector<PdfObject> pages = pdf.pages();
    for (const PdfObject& page : pages) {
        ++number;
        PdfPageText text(pdf, fonts);
        text.run(page);
        for (const std::string& p : text.paragraphs()) {
            addParagraph(doc, p);
            doc.pages.resize(doc.paragraphs.size(), number);
        }
    }
    if (pages.empty()) throw ReadError("PDF: 쪽을 찾지 못했습니다");
    return doc;
}

}  // namespace hanseek
