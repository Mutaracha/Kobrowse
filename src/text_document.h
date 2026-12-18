#ifndef KOBROWSE_TEXT_DOCUMENT_H
#define KOBROWSE_TEXT_DOCUMENT_H

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include "atomic_file_ops.h"
#include <QRegExp>
#include "file_kind.h"
#include "file_policy.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <cerrno>
#include <functional>
#include <cstdint>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

// Hard 1 MiB limit on input and encoded output. Opening a file within the
// limit does not ask for confirmation.
const qint64 kTextEditorMaxBytes = 1024 * 1024;

enum TextDocumentEncoding {
    TextUtf8 = 0,
    TextUtf8Bom = 1,
    TextUtf16Le = 2,
    TextUtf16Be = 3,
    TextCp1251 = 4
};

enum TextInspectStatus {
    TextInspectOk = 0,
    TextInspectTooLarge,
    TextInspectError
};

struct TextDocumentData {
    QString text;
    TextDocumentEncoding encoding;
    bool crlf;
    bool readOnly;
    qint64 byteSize;
    QByteArray diskDigest;
    QByteArray lineEndings; // one L (LF), D (CRLF), or R (CR) per normalized break
    qint64 preflightMs = -1, inspectMs = 0, readMs = 0, decodeMs = 0;
    TextDocumentData()
        : encoding(TextUtf8), crlf(false), readOnly(false), byteSize(0) {}
};

inline QString textEncodingLabel(TextDocumentEncoding encoding) {
    switch (encoding) {
    case TextUtf8Bom: return QString::fromLatin1("UTF-8 BOM");
    case TextUtf16Le: return QString::fromLatin1("UTF-16LE");
    case TextUtf16Be: return QString::fromLatin1("UTF-16BE");
    case TextCp1251:  return QString::fromLatin1("CP1251");
    case TextUtf8:
    default:          return QString::fromLatin1("UTF-8");
    }
}

namespace KobrowseTextDetail {

inline const uint16_t *cp1251UpperTable() {
    static const uint16_t table[128] = {
        0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021,
        0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
        0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0xFFFD, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
        0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7,
        0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
        0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
        0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457,
        0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417,
        0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F,
        0x0420, 0x0421, 0x0422, 0x0423, 0x0424, 0x0425, 0x0426, 0x0427,
        0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F,
        0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437,
        0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F,
        0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447,
        0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D, 0x044E, 0x044F
    };
    return table;
}

inline bool allowedTextControlByte(unsigned char b) {
    // Allow TAB, LF, VT, FF, CR, and ESC (ANSI log sequences).
    return b == 0x09 || b == 0x0A || b == 0x0B || b == 0x0C || b == 0x0D || b == 0x1B;
}

inline bool containsBinaryByte(const QByteArray &raw, int offset) {
    const unsigned char *bytes = reinterpret_cast<const unsigned char *>(raw.constData());
    const int n = raw.size();
    for (int i = offset; i < n; ++i) {
        const unsigned char b = bytes[i];
        if (b < 0x20 && !allowedTextControlByte(b)) return true;
        if (b == 0x7F) return true;
    }
    return false;
}

inline bool isValidStrictUtf8(const QByteArray &raw, int offset) {
    const unsigned char *bytes = reinterpret_cast<const unsigned char *>(raw.constData());
    const int n = raw.size();
    int i = offset;
    while (i < n) {
        const unsigned char b0 = bytes[i];
        if (b0 < 0x80) {
            if (b0 < 0x20 && !allowedTextControlByte(b0)) return false;
            if (b0 == 0x7F) return false;
            ++i;
            continue;
        }
        int len = 0;
        uint32_t cp = 0, minCp = 0;
        if ((b0 & 0xE0) == 0xC0) { len = 2; cp = b0 & 0x1F; minCp = 0x80; }
        else if ((b0 & 0xF0) == 0xE0) { len = 3; cp = b0 & 0x0F; minCp = 0x800; }
        else if ((b0 & 0xF8) == 0xF0) { len = 4; cp = b0 & 0x07; minCp = 0x10000; }
        else return false;
        if (i + len > n) return false;
        for (int k = 1; k < len; ++k) {
            const unsigned char bk = bytes[i + k];
            if ((bk & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (bk & 0x3F);
        }
        if (cp < minCp || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        i += len;
    }
    return true;
}

inline bool tryDecodeUtf16WithBom(const QByteArray &raw, bool littleEndian, QString &decoded) {
    if (raw.size() < 2 || (raw.size() % 2) != 0) return false;
    const unsigned char *bytes = reinterpret_cast<const unsigned char *>(raw.constData());
    const int units = (raw.size() - 2) / 2;
    decoded.clear();
    decoded.reserve(units);
    for (int i = 0; i < units; ++i) {
        const unsigned char b0 = bytes[2 + i * 2];
        const unsigned char b1 = bytes[2 + i * 2 + 1];
        const uint16_t u = littleEndian ? uint16_t(b0 | (uint16_t(b1) << 8))
                                        : uint16_t((uint16_t(b0) << 8) | b1);
        if (u == 0 || (u < 0x20 && !allowedTextControlByte(static_cast<unsigned char>(u))) || u == 0x7F)
            return false;
        if (u >= 0xD800 && u <= 0xDBFF) {
            if (i + 1 >= units) return false;
            const unsigned char n0 = bytes[2 + (i + 1) * 2];
            const unsigned char n1 = bytes[2 + (i + 1) * 2 + 1];
            const uint16_t low = littleEndian ? uint16_t(n0 | (uint16_t(n1) << 8))
                                              : uint16_t((uint16_t(n0) << 8) | n1);
            if (low < 0xDC00 || low > 0xDFFF) return false;
            decoded.append(QChar(u));
            decoded.append(QChar(low));
            ++i;
            continue;
        }
        if (u >= 0xDC00 && u <= 0xDFFF) return false;
        decoded.append(QChar(u));
    }
    return true;
}

inline QString normalizeLineEndings(const QString &rawText, bool &hadCrlf, QByteArray *endings = nullptr) {
    hadCrlf = rawText.contains(QLatin1String("\r\n"));
    if (endings) endings->clear();
    if (!hadCrlf && !rawText.contains(QLatin1Char('\r'))) {
        if (endings) endings->fill('L', rawText.count(QLatin1Char('\n')));
        return rawText;
    }
    QString out;
    out.reserve(rawText.size());
    for (int i = 0; i < rawText.size(); ++i) {
        const QChar ch = rawText.at(i);
        if (ch == QLatin1Char('\r')) {
            const bool pair = i + 1 < rawText.size() && rawText.at(i + 1) == QLatin1Char('\n');
            if (pair) ++i;
            if (endings) endings->append(pair ? 'D' : 'R');
            out.append(QLatin1Char('\n'));
        } else {
            if (endings && ch == QLatin1Char('\n')) endings->append('L');
            out.append(ch);
        }
    }
    return out;
}

inline bool validNewLocalFileName(const QString &name) {
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")
        || name.contains(QLatin1Char('/')) || name.contains(QLatin1Char('\\'))
        || name.contains(QChar(0)) || name.contains(QLatin1Char('\n'))
        || name.contains(QLatin1Char('\r')))
        return false;
    if (name.size() > 255 || name.endsWith(QLatin1Char('.')) || name.endsWith(QLatin1Char(' ')))
        return false;
    for (int i = 0; i < name.size(); ++i) {
        const ushort u = name.at(i).unicode();
        if (u < 32 || u == 127 || QString::fromLatin1(":*?\"<>|").contains(name.at(i)))
            return false;
    }
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    if (dot <= 0) return false; // non-empty stem before extension is required
    const QString stem = name.section(QLatin1Char('.'), 0, 0).toUpper();
    if (stem.isEmpty() || stem == QLatin1String("CON") || stem == QLatin1String("PRN")
        || stem == QLatin1String("AUX") || stem == QLatin1String("NUL")
        || (stem.size() == 4
            && (stem.startsWith(QLatin1String("COM")) || stem.startsWith(QLatin1String("LPT")))
            && stem.at(3) >= QLatin1Char('1') && stem.at(3) <= QLatin1Char('9')))
        return false;
    return true;
}

inline QString formatMarkdownSpan(const QString &escaped) {
    QString out = escaped;
    // Links: [label](url) -> underlined label (monochrome e-ink friendly).
    int pos = 0;
    while ((pos = out.indexOf(QLatin1Char('['), pos)) >= 0) {
        const int closeBracket = out.indexOf(QLatin1String("]("), pos + 1);
        if (closeBracket < 0) break;
        const int closeParen = out.indexOf(QLatin1Char(')'), closeBracket + 2);
        if (closeParen < 0) break;
        const QString label = out.mid(pos + 1, closeBracket - pos - 1);
        const QString replacement = QLatin1String("<u>") + label + QLatin1String("</u>");
        out.replace(pos, closeParen - pos + 1, replacement);
        pos += replacement.size();
    }
    // Bold: **...** and __...__
    const char *boldMarkers[] = { "**", "__" };
    for (const char *markerStr : boldMarkers) {
        const QLatin1String marker(markerStr);
        int start = 0;
        while ((start = out.indexOf(marker, start)) >= 0) {
            const int end = out.indexOf(marker, start + 2);
            if (end < 0) break;
            if (end > start + 2) {
                const QString inner = out.mid(start + 2, end - start - 2);
                const QString repl = QLatin1String("<b>") + inner + QLatin1String("</b>");
                out.replace(start, end - start + 2, repl);
                start += repl.size();
            } else {
                start += 2;
            }
        }
    }
    // Underscores inside identifiers are literal, not emphasis.
    const QRegExp underscore(QString::fromUtf8("(^|[^\\w_])_([^_\\s](?:[^_]*[^_\\s])?)_(?![\\w_])"));
    out.replace(underscore, QString::fromLatin1("\\1<i>\\2</i>"));
    const QRegExp asterisk(QString::fromLatin1("(^|[^*])\\*([^*\\s](?:[^*]*[^*\\s])?)\\*(?!\\*)"));
    out.replace(asterisk, QString::fromLatin1("\\1<i>\\2</i>"));
    return out;
}

inline QString renderMarkdownInline(const QString &line) {
    // Protect code from emphasis, but allow emphasis to enclose a code span.
    QString key = QString(QChar(0xe000));
    while (line.contains(key)) key += QChar(0xe000);
    QString escaped;
    QStringList code;
    int pos = 0;
    while (pos < line.size()) {
        const int tick = line.indexOf(QLatin1Char('`'), pos);
        const int close = tick < 0 ? -1 : line.indexOf(QLatin1Char('`'), tick + 1);
        if (close < 0) { escaped += line.mid(pos).toHtmlEscaped(); break; }
        escaped += line.mid(pos, tick - pos).toHtmlEscaped();
        escaped += key + QString::number(code.size()) + QChar(0xe001);
        code << (QLatin1String("<code style=\"background-color:#e8e8e8;\">")
                 + line.mid(tick + 1, close - tick - 1).toHtmlEscaped() + QLatin1String("</code>"));
        pos = close + 1;
    }
    QString result = formatMarkdownSpan(escaped);
    // Restore in one pass so even large documents with many spans stay cheap.
    int next = result.indexOf(key);
    while (next >= 0) {
        const int end = result.indexOf(QChar(0xe001), next + key.size());
        if (end < 0) break;
        const int index = result.mid(next + key.size(), end - next - key.size()).toInt();
        const QString span = code.value(index);
        result.replace(next, end - next + 1, span);
        next = result.indexOf(key, next + span.size());
    }
    return result;
}

} // namespace KobrowseTextDetail

inline bool decodeTextBytes(const QByteArray &raw, TextDocumentData &out, QString &error) {
    error.clear();
    out.byteSize = raw.size();
    out.lineEndings.clear();
    out.diskDigest.clear();
    if (raw.isEmpty()) {
        out.text.clear();
        out.encoding = TextUtf8;
        out.crlf = false;
        return true;
    }
    const unsigned char *bytes = reinterpret_cast<const unsigned char *>(raw.constData());
    if (raw.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) {
        if (!KobrowseTextDetail::isValidStrictUtf8(raw, 3)) {
            error = QCoreApplication::translate("TextDocument", "Бинарный или повреждённый UTF-8 файл нельзя открыть");
            return false;
        }
        const QString decoded = QString::fromUtf8(raw.constData() + 3, raw.size() - 3);
        out.encoding = TextUtf8Bom;
        out.text = KobrowseTextDetail::normalizeLineEndings(decoded, out.crlf, &out.lineEndings);
        return true;
    }
    if (raw.size() >= 2 && bytes[0] == 0xFE && bytes[1] == 0xFF) {
        QString decoded;
        if (KobrowseTextDetail::tryDecodeUtf16WithBom(raw, false, decoded)) {
            out.encoding = TextUtf16Be;
            out.text = KobrowseTextDetail::normalizeLineEndings(decoded, out.crlf, &out.lineEndings);
            return true;
        }
    }
    if (raw.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE) {
        // Distinguish real UTF-16LE (which contains zero high bytes for ASCII/newlines
        // or valid UTF-16 units) from a 2-byte CP1251 string only when UTF-16LE has NULs
        // or fails strict UTF-8 and contains even length with ASCII high-zero bytes.
        bool hasHighZeroOrControl = false;
        for (int i = 3; i < raw.size(); i += 2) {
            if (bytes[i] == 0x00 || bytes[i] == 0x04) { hasHighZeroOrControl = true; break; }
        }
        if (raw.size() == 2 || hasHighZeroOrControl) {
            QString decoded;
            if (KobrowseTextDetail::tryDecodeUtf16WithBom(raw, true, decoded)) {
                out.encoding = TextUtf16Le;
                out.text = KobrowseTextDetail::normalizeLineEndings(decoded, out.crlf, &out.lineEndings);
                return true;
            }
        }
    }
    if (KobrowseTextDetail::containsBinaryByte(raw, 0)) {
        error = QCoreApplication::translate("TextDocument", "Бинарный файл нельзя открыть как текст");
        return false;
    }
    if (KobrowseTextDetail::isValidStrictUtf8(raw, 0)) {
        const QString decoded = QString::fromUtf8(raw.constData(), raw.size());
        out.encoding = TextUtf8;
        out.text = KobrowseTextDetail::normalizeLineEndings(decoded, out.crlf, &out.lineEndings);
        return true;
    }
    const uint16_t *cp1251 = KobrowseTextDetail::cp1251UpperTable();
    QString decoded;
    decoded.reserve(raw.size());
    for (int i = 0; i < raw.size(); ++i) {
        const unsigned char b = bytes[i];
        if (b < 0x80) {
            decoded.append(QLatin1Char(static_cast<char>(b)));
        } else {
            const uint16_t u = cp1251[b - 0x80];
            if (u == 0xFFFD) {
                error = QCoreApplication::translate("TextDocument", "Бинарный файл нельзя открыть как текст");
                return false;
            }
            decoded.append(QChar(u));
        }
    }
    out.encoding = TextCp1251;
    out.text = KobrowseTextDetail::normalizeLineEndings(decoded, out.crlf, &out.lineEndings);
    return true;
}

inline QByteArray textLineEndingsForSave(const QByteArray &original, int count, bool crlf) {
    QByteArray result = original.left(count);
    const char fallback = original.isEmpty() ? (crlf ? 'D' : 'L') : original.at(0);
    if (result.size() < count) result.append(QByteArray(count - result.size(), fallback));
    return result;
}

inline QByteArray encodeTextBytes(const QString &text, TextDocumentEncoding &encodingInOut, bool crlf,
                                  const QByteArray *lineEndings = nullptr) {
    bool dummyCrlf = false;
    QString normalized = KobrowseTextDetail::normalizeLineEndings(text, dummyCrlf);
    if (lineEndings) {
        const QByteArray endings = textLineEndingsForSave(*lineEndings, normalized.count(QLatin1Char('\n')), crlf);
        QString restored;
        restored.reserve(normalized.size() + endings.count('D'));
        int index = 0;
        for (const QChar c : normalized) {
            if (c != QLatin1Char('\n')) { restored.append(c); continue; }
            const char ending = endings.at(index++);
            if (ending != 'L') restored.append(QLatin1Char('\r'));
            if (ending != 'R') restored.append(QLatin1Char('\n'));
        }
        normalized.swap(restored);
    } else if (crlf) normalized.replace(QLatin1String("\n"), QLatin1String("\r\n"));

    if (encodingInOut == TextCp1251) {
        const uint16_t *cp1251 = KobrowseTextDetail::cp1251UpperTable();
        QByteArray encoded;
        encoded.reserve(normalized.size());
        bool allMapped = true;
        for (int i = 0; i < normalized.size(); ++i) {
            const QChar ch = normalized.at(i);
            if (ch.isSurrogate()) { allMapped = false; break; }
            const ushort u = ch.unicode();
            if (u < 0x80) {
                encoded.append(static_cast<char>(u));
                continue;
            }
            int found = -1;
            for (int k = 0; k < 128; ++k) {
                if (cp1251[k] != 0xFFFD && cp1251[k] == u) { found = 0x80 + k; break; }
            }
            if (found < 0) { allMapped = false; break; }
            encoded.append(static_cast<char>(static_cast<unsigned char>(found)));
        }
        if (allMapped) return encoded;
        encodingInOut = TextUtf8;
    }

    if (encodingInOut == TextUtf16Le || encodingInOut == TextUtf16Be) {
        const bool le = (encodingInOut == TextUtf16Le);
        QByteArray encoded;
        encoded.reserve(2 + normalized.size() * 2);
        encoded.append(le ? '\xFF' : '\xFE');
        encoded.append(le ? '\xFE' : '\xFF');
        for (int i = 0; i < normalized.size(); ++i) {
            const ushort u = normalized.at(i).unicode();
            if (le) {
                encoded.append(static_cast<char>(u & 0xFF));
                encoded.append(static_cast<char>((u >> 8) & 0xFF));
            } else {
                encoded.append(static_cast<char>((u >> 8) & 0xFF));
                encoded.append(static_cast<char>(u & 0xFF));
            }
        }
        return encoded;
    }

    QByteArray utf8 = normalized.toUtf8();
    if (encodingInOut == TextUtf8Bom) utf8.prepend("\xEF\xBB\xBF", 3);
    return utf8;
}

inline TextInspectStatus inspectTextDocument(const QString &root, const QString &trash,
                                             const QString &path, qint64 &sizeOut,
                                             QString &errorOut, bool trashPreview = false) {
    sizeOut = 0;
    errorOut.clear();
    const QString cleanPath = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    const QString cleanTrash = trash.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(trash).absoluteFilePath());
    if (((!cleanTrash.isEmpty() && pathWithin(cleanPath, cleanTrash)) || trashSubtreePath(root, path))
        && !(trashPreview && pathWithin(cleanPath, cleanTrash) && !isTrashMetadataPath(cleanTrash, cleanPath))) {
        errorOut = QCoreApplication::translate("TextDocument", "Открытие и правка файлов в корзине недоступны");
        return TextInspectError;
    }
    if (!safeLocalPath(root, path)) {
        errorOut = QCoreApplication::translate("TextDocument", "Ссылка или путь вне накопителя недоступен");
        return TextInspectError;
    }
    const QFileInfo fi(cleanPath);
    const QByteArray name = QFile::encodeName(fi.fileName());
    if (name.isEmpty() || QFile::decodeName(name) != fi.fileName()) {
        errorOut = QCoreApplication::translate("TextDocument", "Недопустимое имя файла");
        return TextInspectError;
    }
    const int dirFd = openLocalDirectoryFd(root, fi.absolutePath());
    if (dirFd < 0) {
        errorOut = QCoreApplication::translate("TextDocument", "Нет доступа к папке файла");
        return TextInspectError;
    }
    struct stat st;
    const int rc = ::fstatat(dirFd, name.constData(), &st, AT_SYMLINK_NOFOLLOW);
    ::close(dirFd);
    if (rc != 0 || !S_ISREG(st.st_mode)) {
        errorOut = QCoreApplication::translate("TextDocument", "Файл недоступен или не является обычным файлом");
        return TextInspectError;
    }
    sizeOut = static_cast<qint64>(st.st_size);
    if (sizeOut > kTextEditorMaxBytes) {
        errorOut = QCoreApplication::translate("TextDocument", "Файл слишком велик для просмотра и правки (макс. 1 МиБ)");
        return TextInspectTooLarge;
    }
    return TextInspectOk;
}

inline bool loadTextDocument(const QString &root, const QString &trash, const QString &path,
                             bool allowAdds, bool allowKobo,
                             TextDocumentData &out, QString &errorOut, bool trashPreview = false) {
    QElapsedTimer phase; phase.start();
    qint64 inspectedSize = 0;
    const TextInspectStatus status = inspectTextDocument(root, trash, path, inspectedSize, errorOut, trashPreview);
    if (status == TextInspectError || status == TextInspectTooLarge) return false;
    const qint64 inspectMs = phase.restart();

    const QFileInfo fi(QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    const QByteArray name = QFile::encodeName(fi.fileName());
    const int dirFd = openLocalDirectoryFd(root, fi.absolutePath());
    if (dirFd < 0) {
        errorOut = QCoreApplication::translate("TextDocument", "Нет доступа к папке файла");
        return false;
    }
    const int fd = ::openat(dirFd, name.constData(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    ::close(dirFd);
    if (fd < 0) {
        errorOut = QCoreApplication::translate("TextDocument", "Не удалось открыть файл для чтения");
        return false;
    }
    struct stat st;
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        errorOut = QCoreApplication::translate("TextDocument", "Файл недоступен или изменился");
        return false;
    }
    if (static_cast<qint64>(st.st_size) > kTextEditorMaxBytes) {
        ::close(fd);
        errorOut = QCoreApplication::translate("TextDocument", "Файл слишком велик для просмотра и правки (макс. 1 МиБ)");
        return false;
    }
    QByteArray raw;
    raw.reserve(int(st.st_size));
    char buf[16384];
    bool readOk = true;
    for (;;) {
        const ssize_t got = ::read(fd, buf, sizeof(buf));
        if (got < 0) {
            if (errno == EINTR) continue;
            readOk = false;
            break;
        }
        if (got == 0) break;
        if (raw.size() + got > kTextEditorMaxBytes) {
            ::close(fd);
            errorOut = QCoreApplication::translate("TextDocument", "Файл слишком велик для просмотра и правки (макс. 1 МиБ)");
            return false;
        }
        raw.append(buf, int(got));
    }
    ::close(fd);
    if (!readOk) {
        errorOut = QCoreApplication::translate("TextDocument", "Ошибка чтения файла");
        return false;
    }
    const qint64 readMs = phase.restart();
    if (!decodeTextBytes(raw, out, errorOut)) return false;
    out.diskDigest = QCryptographicHash::hash(raw, QCryptographicHash::Sha256);
    out.inspectMs = inspectMs;
    out.readMs = readMs;
    out.decodeMs = phase.elapsed();

    const QString parent = fi.absolutePath();
    out.readOnly = trashPreview || readOnlyLocalEntry(root, trash, fi.absoluteFilePath(), allowAdds, allowKobo)
        || !writableLocalDirectory(root, parent, allowAdds, allowKobo)
        || (::access(QFile::encodeName(fi.absoluteFilePath()).constData(), W_OK) != 0);
    return true;
}

struct TextSaveOptions {
    const QByteArray *expectedDigest = nullptr;
    const QByteArray *lineEndings = nullptr;
    QByteArray *savedDigest = nullptr;
    bool *conflict = nullptr;
    bool createOnly = false;
    bool preserveEncoding = false;
};

inline bool textTargetMatches(int dirFd, const QByteArray &name, const QByteArray &expected) {
    const int fd = ::openat(dirFd, name.constData(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return false;
    struct stat st;
    bool ok = ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size <= kTextEditorMaxBytes;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    qint64 total = 0;
    char buffer[16384];
    while (ok) {
        const ssize_t n = ::read(fd, buffer, sizeof(buffer));
        if (n < 0 && errno == EINTR) continue;
        if (n == 0) break;
        if (n < 0 || (total += n) > kTextEditorMaxBytes) { ok = false; break; }
        hash.addData(buffer, int(n));
    }
    // A replacement during the read must not validate an unlinked inode.
    struct stat current;
    ok = ok && ::fstatat(dirFd, name.constData(), &current, AT_SYMLINK_NOFOLLOW) == 0
        && current.st_dev == st.st_dev && current.st_ino == st.st_ino;
    ::close(fd);
    return ok && hash.result() == expected;
}

inline bool saveTextDocument(const QString &root, const QString &trash, const QString &path,
                             const QString &text, TextDocumentEncoding &encodingInOut, bool crlf,
                             bool allowAdds, bool allowKobo, QString &errorOut,
                             const TextSaveOptions &options = TextSaveOptions()) {
    errorOut.clear();
    if (options.conflict) *options.conflict = false;
    const QString cleanPath = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    const QString cleanTrash = trash.isEmpty() ? QString() : QDir::cleanPath(QFileInfo(trash).absoluteFilePath());
    if ((!cleanTrash.isEmpty() && pathWithin(cleanPath, cleanTrash)) || trashSubtreePath(root, path)) {
        errorOut = QCoreApplication::translate("TextDocument", "Сохранение файлов в корзине недоступно");
        return false;
    }
    const QFileInfo fi(cleanPath);
    const QString parent = fi.absolutePath();
    if (!safeLocalPath(root, cleanPath, true)
        || !writableLocalDirectory(root, parent, allowAdds, allowKobo)
        || protectedLocalPath(root, cleanPath, allowAdds, allowKobo)) {
        errorOut = QCoreApplication::translate("TextDocument", "Файл или папка защищены от записи");
        return false;
    }
    const QByteArray targetName = QFile::encodeName(fi.fileName());
    if (targetName.isEmpty() || QFile::decodeName(targetName) != fi.fileName()) {
        errorOut = QCoreApplication::translate("TextDocument", "Недопустимое имя файла");
        return false;
    }
    TextDocumentEncoding chosenEncoding = encodingInOut;
    const QByteArray payload = encodeTextBytes(text, chosenEncoding, crlf, options.lineEndings);
    if (options.preserveEncoding && chosenEncoding != encodingInOut) {
        errorOut = QCoreApplication::translate("TextDocument", "Не все символы доступны в исходной кодировке");
        return false;
    }
    if (payload.size() > kTextEditorMaxBytes) {
        errorOut = QCoreApplication::translate("TextDocument", "Размер текста превышает допустимый предел (1 МиБ)");
        return false;
    }
    const int dirFd = openLocalDirectoryFd(root, parent);
    if (dirFd < 0) {
        errorOut = QCoreApplication::translate("TextDocument", "Папка недоступна для записи");
        return false;
    }
    const auto unchanged = [&]() {
        if (!options.expectedDigest || textTargetMatches(dirFd, targetName, *options.expectedDigest)) return true;
        if (options.conflict) *options.conflict = true;
        errorOut = QCoreApplication::translate("TextDocument", "Файл изменился после открытия");
        return false;
    };
    if (!unchanged()) { ::close(dirFd); return false; }
    struct stat existing;
    if (::fstatat(dirFd, targetName.constData(), &existing, AT_SYMLINK_NOFOLLOW) == 0) {
        if (options.createOnly) {
            ::close(dirFd);
            errorOut = atomicRenameError(EEXIST);
            return false;
        }
        if (!S_ISREG(existing.st_mode)) {
            ::close(dirFd);
            errorOut = QCoreApplication::translate("TextDocument", "Нельзя перезаписать ссылку или папку");
            return false;
        }
    } else if (errno != ENOENT) {
        ::close(dirFd);
        errorOut = QCoreApplication::translate("TextDocument", "Не удалось проверить целевой файл");
        return false;
    }

    QByteArray tmpName;
    int tmpFd = -1;
    const long pid = static_cast<long>(::getpid());
    for (int attempt = 0; attempt < 256; ++attempt) {
        const QString candidate = QString::fromLatin1(".kobrowse_edit_%1_%2.kobrowse_tmp")
                                      .arg(pid).arg(attempt);
        tmpName = QFile::encodeName(candidate);
        tmpFd = ::openat(dirFd, tmpName.constData(),
                         O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666);
        if (tmpFd >= 0) break;
        if (errno != EEXIST) break;
    }
    if (tmpFd < 0) {
        ::close(dirFd);
        errorOut = QCoreApplication::translate("TextDocument", "Не удалось создать временный файл для сохранения");
        return false;
    }

    int writtenTotal = 0;
    bool writeOk = true;
    while (writtenTotal < payload.size()) {
        const ssize_t put = ::write(tmpFd, payload.constData() + writtenTotal,
                                    size_t(payload.size() - writtenTotal));
        if (put < 0) {
            if (errno == EINTR) continue;
            writeOk = false;
            break;
        }
        if (put == 0) { writeOk = false; break; }
        writtenTotal += int(put);
    }
    if (writeOk && ::fsync(tmpFd) != 0) writeOk = false;
    if (::close(tmpFd) != 0) writeOk = false;
    if (!writeOk) {
        ::unlinkat(dirFd, tmpName.constData(), 0);
        ::close(dirFd);
        errorOut = QCoreApplication::translate("TextDocument", "Ошибка записи файла (проверьте свободное место)");
        return false;
    }

    // Narrow the race window with the final check after staging. renameat
    // cannot compare-and-swap against a concurrent in-place external writer.
    if (!unchanged()) {
        ::unlinkat(dirFd, tmpName.constData(), 0);
        ::close(dirFd);
        return false;
    }
    if (!options.createOnly && ::fstatat(dirFd, targetName.constData(), &existing, AT_SYMLINK_NOFOLLOW) == 0
        && !S_ISREG(existing.st_mode)) {
        ::unlinkat(dirFd, tmpName.constData(), 0);
        ::close(dirFd);
        errorOut = QCoreApplication::translate("TextDocument", "Целевой путь изменился во время сохранения");
        return false;
    }
    int publishError = 0;
    if (options.createOnly) {
        publishError = kernelRenameNoReplace(dirFd, tmpName.constData(), dirFd, targetName.constData());
        if (publishError == ENOSYS || publishError == EINVAL || publishError == EOPNOTSUPP)
            publishError = renameOverReservation(dirFd, tmpName.constData(), dirFd, targetName.constData(), false);
    } else if (::renameat(dirFd, tmpName.constData(), dirFd, targetName.constData()) != 0) {
        publishError = errno;
    }
    if (publishError) {
        ::unlinkat(dirFd, tmpName.constData(), 0);
        ::close(dirFd);
        errorOut = atomicRenameError(publishError, fi.fileName());
        return false;
    }
    ::close(dirFd);
    ::sync();
    if (options.savedDigest) *options.savedDigest = QCryptographicHash::hash(payload, QCryptographicHash::Sha256);
    encodingInOut = chosenEncoding;
    return true;
}

inline bool createLocalTextFile(const QString &root, const QString &parent, const QString &rawName,
                                QString &createdPath, QString &errorOut,
                                bool allowAdds = false, bool allowKobo = false) {
    createdPath.clear();
    errorOut.clear();
    QString finalName = rawName;
    if (!finalName.isEmpty() && !finalName.contains(QLatin1Char('.')))
        finalName += QLatin1String(".txt");

    if (!KobrowseTextDetail::validNewLocalFileName(finalName)) {
        errorOut = QCoreApplication::translate("TextDocument", "Недопустимое имя");
        return false;
    }
    if (!isTextFileName(finalName)) {
        errorOut = QCoreApplication::translate("TextDocument", "Разрешены только расширения .txt, .log, .md, .json, .ini, .conf");
        return false;
    }
    if (!safeLocalPath(root, parent) || !QFileInfo(parent).isDir()
        || !writableLocalDirectory(root, parent, allowAdds, allowKobo)) {
        errorOut = QCoreApplication::translate("TextDocument", "Папка недоступна для изменений");
        return false;
    }
    QFileInfoList existing;
    if (!operationEntries(parent, existing)) {
        errorOut = QCoreApplication::translate("TextDocument", "Не удалось прочитать папку");
        return false;
    }
    const QString folded = finalName.normalized(QString::NormalizationForm_C).toCaseFolded();
    for (const QFileInfo &item : existing) {
        if (item.fileName().normalized(QString::NormalizationForm_C).toCaseFolded() == folded) {
            errorOut = QCoreApplication::translate("TextDocument", "Имя уже занято или недоступно");
            return false;
        }
    }
    const QString dest = QDir(parent).filePath(finalName);
    if (protectedLocalPath(root, dest, allowAdds, allowKobo)
        || !safeLocalPath(root, dest, true)
        || QFileInfo(dest).exists() || QFileInfo(dest).isSymLink()) {
        errorOut = QCoreApplication::translate("TextDocument", "Имя уже занято или недоступно");
        return false;
    }
    const int dirFd = openLocalDirectoryFd(root, parent);
    if (dirFd < 0) {
        errorOut = QCoreApplication::translate("TextDocument", "Папка недоступна для изменений");
        return false;
    }
    const QByteArray encodedName = QFile::encodeName(finalName);
    const int fd = ::openat(dirFd, encodedName.constData(),
                            O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0666);
    if (fd < 0) {
        ::close(dirFd);
        errorOut = QCoreApplication::translate("TextDocument", "Не удалось создать файл");
        return false;
    }
    ::fsync(fd);
    ::close(fd);
    ::close(dirFd);
    ::sync();
    createdPath = QDir::cleanPath(dest);
    return true;
}

inline QString renderMarkdownToHtml(const QString &markdown, int markerSize = 16, int codePx = 0,
                                    const std::function<int(const QStringList &)> &fitCode = {}) {
    bool dummyCrlf = false;
    const QString normalized = KobrowseTextDetail::normalizeLineEndings(markdown, dummyCrlf);
    const QStringList lines = normalized.split(QLatin1Char('\n'));

    QString html = QStringLiteral("<html><head><style>pre,code{font-family:'IBM Plex Mono';%1}</style></head>"
                                  "<body style=\"color:#000000;background-color:#ffffff;\">")
        .arg(codePx > 0 ? QStringLiteral("font-size:%1px;").arg(codePx) : QString());
    bool inCode = false;
    QStringList codeLines;
    const auto flushCode = [&]() {
        const int fitted = fitCode && !codeLines.isEmpty() ? fitCode(codeLines) : codePx;
        const QString size = fitted > 0 ? QStringLiteral("font-size:%1px;").arg(fitted) : QString();
        html += QStringLiteral("<pre style=\"background-color:#eeeeee;padding:8px;margin-top:6px;"
                               "margin-bottom:8px;white-space:pre-wrap;%1\"><code style=\"%1\">").arg(size);
        html += codeLines.join(QLatin1Char('\n')).toHtmlEscaped();
        html += QLatin1String("</code></pre>");
        codeLines.clear();
    };
    bool hasListItem = false;
    int listIndentPx = 12;
    QString listPrefix;
    QStringList listLines;
    QStringList paragraphLines;

    const auto markerImage = [markerSize](const char *name) {
        return QString::fromLatin1("<img src=\"kobrowse-md:%1\" width=\"%2\" height=\"%2\"/> ")
            .arg(QLatin1String(name)).arg(markerSize);
    };

    auto flushParagraph = [&]() {
        if (paragraphLines.isEmpty()) return;
        html += QLatin1String("<p style=\"margin-top:6px;margin-bottom:8px;\">")
              + paragraphLines.join(QLatin1String("<br/>"))
              + QLatin1String("</p>");
        paragraphLines.clear();
    };
    auto flushListItem = [&]() {
        if (!hasListItem) return;
        html += QString::fromLatin1("<p style=\"margin-left:%1px;text-indent:-%4px;margin-top:4px;margin-bottom:6px;\">%2%3</p>")
                    .arg(listIndentPx)
                    .arg(listPrefix)
                    .arg(listLines.join(QLatin1String(" ")))
                    .arg(markerSize * 2);
        listLines.clear();
        listPrefix.clear();
        hasListItem = false;
    };

    const auto tableCells = [](QString row) {
        row = row.trimmed();
        if (row.startsWith(QLatin1Char('|'))) row.remove(0, 1);
        if (row.endsWith(QLatin1Char('|'))) row.chop(1);
        return row.split(QLatin1Char('|'));
    };
    for (int i = 0; i < lines.size(); ++i) {
        const QString &line = lines.at(i);
        const QString trimmed = line.trimmed();
        int leadingSpaces = 0;
        for (int j = 0; j < line.size() && line.at(j).isSpace(); ++j)
            leadingSpaces += line.at(j) == QLatin1Char('\t') ? 4 : 1;

        if (trimmed.startsWith(QLatin1String("```"))) {
            flushParagraph();
            flushListItem();
            if (inCode) flushCode();
            inCode = !inCode;
            continue;
        }
        if (inCode) {
            if (i + 1 < lines.size() || !line.isEmpty()) codeLines << line;
            continue;
        }
        if (trimmed.isEmpty()) {
            flushParagraph();
            flushListItem();
            continue;
        }
        // Horizontal rule: ---, ***, ___
        if (trimmed.size() >= 3) {
            const QChar rch = trimmed.at(0);
            if (rch == QLatin1Char('-') || rch == QLatin1Char('*') || rch == QLatin1Char('_')) {
                bool rule = true;
                int count = 0;
                for (int k = 0; k < trimmed.size(); ++k) {
                    if (trimmed.at(k) == rch) ++count;
                    else if (!trimmed.at(k).isSpace()) { rule = false; break; }
                }
                if (rule && count >= 3) {
                    flushParagraph();
                    flushListItem();
                    html += QLatin1String("<hr/>");
                    continue;
                }
            }
        }
        // Headings # .. ######
        if (line.startsWith(QLatin1Char('#'))) {
            int level = 0;
            while (level < line.size() && level < 6 && line.at(level) == QLatin1Char('#'))
                ++level;
            if (level > 0 && level < line.size() && line.at(level).isSpace()) {
                flushParagraph();
                flushListItem();
                const QString headingText = KobrowseTextDetail::renderMarkdownInline(line.mid(level).trimmed());
                html += QString::fromLatin1("<h%1 style=\"margin-top:10px;margin-bottom:6px;\">%2</h%1>")
                            .arg(level).arg(headingText);
                if (level <= 2) html += QLatin1String("<hr/>");
                continue;
            }
        }
        // Blockquote > ...
        if (trimmed.startsWith(QLatin1Char('>'))) {
            flushParagraph();
            flushListItem();
            const QString quoteBody = trimmed.mid(1).trimmed();
            html += QLatin1String("<p style=\"margin-left:18px;margin-top:4px;margin-bottom:6px;\"><i>│ ")
                  + KobrowseTextDetail::renderMarkdownInline(quoteBody)
                  + QLatin1String("</i></p>");
            continue;
        }
        if (trimmed.contains(QLatin1Char('|'))) {
            int separator = i + 1;
            while (separator < lines.size() && lines.at(separator).trimmed().isEmpty()) ++separator;
            const QStringList heading = tableCells(trimmed);
            const QStringList rules = separator < lines.size() ? tableCells(lines.at(separator)) : QStringList();
            bool valid = heading.size() >= 2 && heading.size() == rules.size();
            const QRegExp marker(QLatin1String(":?-{3,}:?"));
            for (const QString &rule : rules) valid = valid && marker.exactMatch(rule.trimmed());
            if (valid) {
                flushParagraph(); flushListItem();
                html += QLatin1String("<table width='100%' border='1' cellspacing='0' cellpadding='5'>");
                const auto addRow = [&](const QStringList &cells, bool header) {
                    html += QLatin1String("<tr>");
                    for (int col = 0; col < heading.size(); ++col) {
                        html += header ? QLatin1String("<th>") : QLatin1String("<td>");
                        html += KobrowseTextDetail::renderMarkdownInline(cells.value(col).trimmed());
                        html += header ? QLatin1String("</th>") : QLatin1String("</td>");
                    }
                    html += QLatin1String("</tr>");
                };
                addRow(heading, true);
                i = separator;
                for (int next = i + 1; next < lines.size(); ++next) {
                    const QString row = lines.at(next).trimmed();
                    if (row.isEmpty()) continue;
                    if (!row.contains(QLatin1Char('|')) || tableCells(row).size() != heading.size()) break;
                    addRow(tableCells(row), false);
                    i = next;
                }
                html += QLatin1String("</table>");
                continue;
            }
        }
        // Unordered list: - item, * item, + item
        if (trimmed.size() >= 2
            && (trimmed.at(0) == QLatin1Char('-') || trimmed.at(0) == QLatin1Char('*') || trimmed.at(0) == QLatin1Char('+'))
            && trimmed.at(1).isSpace()) {
            flushParagraph();
            flushListItem();
            listIndentPx = markerSize * 2 + 8 + qMin(3, leadingSpaces / 2) * markerSize * 2;
            listPrefix = markerImage("bullet");
            QString item = trimmed.mid(2).trimmed();
            if (item.startsWith(QLatin1String("[x] "), Qt::CaseInsensitive) || item.startsWith(QLatin1String("[ ] "))) {
                listPrefix = markerImage(item.at(1).isSpace() ? "unchecked" : "checked");
                item.remove(0, 4);
            }
            listLines << KobrowseTextDetail::renderMarkdownInline(item);
            hasListItem = true;
            continue;
        }
        // Ordered list: 1. item (or 1) item)
        {
            int d = 0;
            while (d < trimmed.size() && trimmed.at(d).isDigit()) ++d;
            if (d > 0 && d + 1 < trimmed.size()
                && (trimmed.at(d) == QLatin1Char('.') || trimmed.at(d) == QLatin1Char(')'))
                && trimmed.at(d + 1).isSpace()) {
                flushParagraph();
                flushListItem();
                listIndentPx = markerSize * 2 + 8 + qMin(3, leadingSpaces / 2) * markerSize * 2;
                listPrefix = QLatin1String("<b>") + trimmed.left(d) + QString(trimmed.at(d)) + QLatin1String("</b> ");
                listLines << KobrowseTextDetail::renderMarkdownInline(trimmed.mid(d + 2).trimmed());
                hasListItem = true;
                continue;
            }
        }

        if (hasListItem) {
            listLines << KobrowseTextDetail::renderMarkdownInline(trimmed);
        } else {
            paragraphLines << KobrowseTextDetail::renderMarkdownInline(line);
        }
    }

    if (inCode) flushCode();
    flushParagraph();
    flushListItem();
    html += QLatin1String("</body></html>");
    return html;
}

#endif
