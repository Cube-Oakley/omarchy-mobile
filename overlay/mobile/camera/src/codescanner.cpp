#include "codescanner.h"

#include <cstring>

extern "C" {
#include "quirc.h"
}

namespace CodeScanner {

QString decode(const QByteArray &luma, QSize size)
{
    if (size.isEmpty() || luma.size() < qsizetype(size.width()) * size.height())
        return {};
    quirc *q = quirc_new();
    if (!q || quirc_resize(q, size.width(), size.height()) < 0) {
        if (q)
            quirc_destroy(q);
        return {};
    }
    int width = 0, height = 0;
    uint8_t *image = quirc_begin(q, &width, &height);
    std::memcpy(image, luma.constData(), size_t(width) * size_t(height));
    quirc_end(q);
    QString text;
    for (int i = 0; i < quirc_count(q) && text.isEmpty(); ++i) {
        quirc_code code;
        quirc_data data;
        quirc_extract(q, i, &code);
        quirc_decode_error_t error = quirc_decode(&code, &data);
        if (error == QUIRC_ERROR_DATA_ECC) {	// seen in a mirror
            quirc_flip(&code);
            error = quirc_decode(&code, &data);
        }
        if (error == QUIRC_SUCCESS)
            text = QString::fromUtf8(reinterpret_cast<const char *>(data.payload), data.payload_len);
    }
    quirc_destroy(q);
    return text;
}

} // namespace CodeScanner
