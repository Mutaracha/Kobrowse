#ifndef KOBROWSE_BUILTIN_KEYBOARD_LAYOUT_H
#define KOBROWSE_BUILTIN_KEYBOARD_LAYOUT_H

#include <QCoreApplication>
#include <QHash>
#include <QString>
#include <QVector>

namespace BuiltinKeyboard {
// Data and geometry shared by the built-in editor and search keyboards.
struct KeyDef {
    QString role;   // out, Sft, Ret, Alt, Cmb, Spc, DB, DF, MB, MF
    double stretch;
};

struct KbLayout {
    QString outputs[4][3];   // [уровень][ряд]
    QVector<KeyDef> keys[4];
};

inline KeyDef KD(const char *role, double stretch = 1.0) {
    KeyDef d; d.role = QString::fromUtf8(role); d.stretch = stretch; return d;
}

inline QVector<KbLayout> makeLayouts() {
    QVector<KbLayout> layouts(4);
    const char *rows[4][3] = {
        {"йцукенгшщзх", "фывапролджэ", "ячсмитьбю"},
        {"qwertyuiop", "asdfghjkl", "zxcvbnm"},
        {"@#$_&-+()/", "*\"':;!?", ""},
        {"~`|•√π÷×§∆", "£¢€¥^°={}\\", "%©®™✓[]"}
    };
    for (int mode = 0; mode < layouts.size(); ++mode) {
        KbLayout &l = layouts[mode];
        for (int r = 0; r < 3; ++r) {
            const QString chars = QString::fromUtf8(rows[mode][r]);
            for (int level = 0; level < 4; ++level)
                l.outputs[level][r] = (mode < 2 && level % 2) ? chars.toUpper() : chars;
            if ((mode < 2 && r == 2) || (mode >= 2 && chars.size() == 7))
                l.keys[r] << KD(mode < 2 ? "Sft" : (mode == 2 ? "More" : "Symbols"), mode == 0 ? 1.0 : 1.53);
            for (int i = 0; i < chars.size(); ++i) l.keys[r] << KD("out");
            if ((mode < 2 && r == 2) || (mode >= 2 && chars.size() == 7)) l.keys[r] << KD("DB", mode == 0 ? 1.0 : 1.53);
        }
        if (mode < 2) {
            l.keys[3] << KD("Symbols", 1.25) << KD("Comma") << KD("Lang") << KD("MB")
                      << KD("Spc", 4.78) << KD("MF") << KD("Period") << KD("Ret", 1.25);
        } else {
            l.keys[3] << KD("ABC", 1.25) << KD("MB") << KD("Spc", 5.8) << KD("MF") << KD("Ret", 1.25);
        }
    }
    return layouts;
}

static const QVector<KbLayout> KB = makeLayouts();
static const QVector<KeyDef> KB_DIGITS(10, KD("Digit"));
inline QString keyboardDigit(int column) { return QString::number((column + 1) % 10); }
inline QString keyboardHoldDigit(int layout, int row, int column) {
    if (layout == 0 && row == 2 && KB[0].outputs[0][row].mid(column, 1) == QString::fromUtf8("ь")) return QString::fromUtf8("ъ");
    if (row != 0 || column < 0) return QString();
    if (layout == 0) return column == 0 ? QString::fromUtf8("ё") : column <= 10 ? keyboardDigit(column - 1) : QString();
    return layout == 1 && column < 10 ? keyboardDigit(column) : QString();
}


// Геометрия Plato: зазор между клавишами равен 0.06 от высоты клавиши.
static const double PADDING_RATIO = 0.06;
inline double maxLayoutWidth(const KbLayout &L) {
    double m = 0;
    for (int r = 0; r < 3; ++r) {
        const QVector<KeyDef> &row = L.keys[r];
        double s = (row.size() + 1) * PADDING_RATIO;
        for (int i = 0; i < row.size(); ++i) s += row.at(i).stretch;
        m = qMax(m, s);
    }
    return m;
}

inline double keyboardRowUnit(const QVector<KeyDef> &row, int available, int gap) {
    double width = 0;
    for (const KeyDef &key : row) width += key.stretch;
    return qMax(1, available - (row.size() + 1) * gap) / width;
}

inline QString layoutName(int index) {
    switch (index) {
    case 0: return QCoreApplication::translate("BuiltinKeyboard", "Русская · ЙЦУКЕН");
    case 1: return QCoreApplication::translate("BuiltinKeyboard", "English · QWERTY");
    case 2: return QStringLiteral("?123");
    case 3: return QStringLiteral("=\\<");
    default: return QString();
    }
}

// Полная таблица DEFAULT_COMBINATIONS из Plato (doc/MANUAL.md, keyboard.rs).
inline const QHash<QString, QString> &combinations() {
    static QHash<QString, QString> m;
    if (m.isEmpty()) {
        static const char *lines[] = {
            "oe œ", "Oe Œ", "ae æ", "AE Æ", "c, ç", "C, Ç",
            "a; ą", "e; ę", "A; Ą", "E; Ę",
            "a~ ã", "o~ õ", "n~ ñ", "A~ Ã", "O~ Õ", "N~ Ñ",
            "a' á", "e' é", "i' í", "o' ó", "u' ú", "y' ý", "z' ź", "s' ś", "c' ć", "n' ń",
            "A' Á", "E' É", "I' Í", "O' Ó", "U' Ú", "Y' Ý", "Z' Ź", "S' Ś", "C' Ć", "N' Ń",
            "a` à", "e` è", "i` ì", "o` ò", "u` ù", "A` À", "E` È", "I` Ì", "O` Ò", "U` Ù",
            "a^ â", "e^ ê", "i^ î", "o^ ô", "u^ û", "w^ ŵ", "y^ ŷ",
            "A^ Â", "E^ Ê", "I^ Î", "O^ Ô", "U^ Û", "W^ Ŵ", "Y^ Ŷ",
            "a: ä", "e: ë", "i: ï", "o: ö", "u: ü", "y: ÿ",
            "A: Ä", "E: Ë", "I: Ï", "O: Ö", "U: Ü", "Y: Ÿ",
            "u\" ű", "o\" ő", "U\" Ű", "O\" Ő",
            "z. ż", "Z. Ż", "th þ", "Th Þ", "ao å", "Ao Å",
            "l/ ł", "d/ đ", "o/ ø", "L/ Ł", "D/ Đ", "O/ Ø",
            "mu µ", "l- £", "pp ¶", "so §", "|- †", "|= ‡",
            "ss ß", "Ss ẞ", "o_ º", "a_ ª", "oo °",
            "!! ¡", "?? ¿", ".- ·", ".= •", ".> ›", ".< ‹",
            "'1 ′", "'2 ″", "[[ ⟦", "]] ⟧",
            "+- ±", "-: ÷", "<= ≤", ">= ≥", "=/ ≠", "-, ¬", "~~ ≈",
            "<< «", ">> »",
            "12 ½", "13 ⅓", "23 ⅔", "14 ¼", "34 ¾", "15 ⅕", "25 ⅖", "35 ⅗", "45 ⅘",
            "16 ⅙", "56 ⅚", "18 ⅛", "38 ⅜", "58 ⅝", "78 ⅞",
            "#f ♭", "#n ♮", "#s ♯", "%o ‰",
            "e= €", "or ®", "oc ©", "op ℗", "tm ™"
        };
        for (unsigned i = 0; i < sizeof(lines) / sizeof(*lines); ++i) {
            const QString s = QString::fromUtf8(lines[i]);
            const int sp = s.indexOf(QLatin1Char(' '));
            if (sp > 0) m.insert(s.left(sp), s.mid(sp + 1));
        }
    }
    return m;
}

class Session {
public:
    int layout() const { return current; }
    int select(int index) {
        current = qBound(0, index, KB.size() - 1);
        if (current < 2) language = current;
        return current;
    }
    int destination(int from, const QString &role) const {
        if (role == "Lang" && from < 2) return 1 - from;
        if (role == "Symbols") return 2;
        if (role == "More") return 3;
        if (role == "ABC") return language;
        return -1;
    }
private:
    int current = 0;
    int language = 0;
};
} // namespace BuiltinKeyboard

#endif
