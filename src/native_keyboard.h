#ifndef KOBROWSE_NATIVE_KEYBOARD_H
#define KOBROWSE_NATIVE_KEYBOARD_H

#include <QObject>
#include <QPointer>
#include <QLineEdit>
#include <QTextEdit>
#include <QWidget>
#include <QLocale>
#include <QTimer>
#include <QString>
#include <functional>
#include <cstddef>

// Opaque Nickel enum passed through the runtime-resolved keyboard API.
enum KeyboardScript : int;

// Kobrowse-owned lifecycle adapter for Nickel's private search and multi-line keyboard.
class NativeKeyboard : public QObject {
    Q_OBJECT
public:
    struct Api {
        void (*constructFrame)(void *, QWidget *);
        void (*destroyFrame)(QWidget *);
        QObject *(*createController)(QWidget *, int, const QLocale &);
        void (*constructReceiver)(void *, QLineEdit *, bool);
        void (*constructTextReceiver)(void *, QTextEdit *, bool);
        void (*setReceiver)(QObject *, QObject *, bool);
        void (*setActionText)(QObject *, const QString &);
        void (*setMultiLineEntry)(QObject *, bool);
        void (*showStandardKeys)(QObject *);
        Api();
        bool complete(bool multiLine = false) const;
        QString missingSymbols(bool multiLine = false) const;
    };

    NativeKeyboard(QWidget *host, QLineEdit *editor);
    NativeKeyboard(QWidget *host, QTextEdit *textEditor);
    // Isolated tests inject fake Qt objects; these constructors are not for Nickel.
    NativeKeyboard(QWidget *host, QLineEdit *editor, const Api &api,
                   size_t frameStorageBytes, size_t receiverStorageBytes);
    NativeKeyboard(QWidget *host, QTextEdit *textEditor, const Api &api,
                   size_t frameStorageBytes, size_t receiverStorageBytes);
    ~NativeKeyboard() override;

    bool showKeyboard();
    void hideKeyboard();
    void reset();
    void place();
    void setActionText(const QString &text) { actionText_ = text; }
    void setLogger(const std::function<void(const QString &)> &logger) { logger_ = logger; }
    bool owns(QWidget *widget) const;

    std::function<void()> submitted;
    std::function<void(int)> heightChanged;

private slots:
    void commit();
    void changeScript(KeyboardScript script);
    void refreshAfterScriptChange();
    void performDeferredReset();

private:
    struct CallbackScope;
    void initTimers();
    QWidget *targetWidget() const;
    bool prerequisitesMet() const;
    bool constructHostFrame();
    bool attachController();
    void resetNow();
    void trace(const QString &message) const;

    QPointer<QWidget> host_;
    QPointer<QLineEdit> editor_;
    QPointer<QTextEdit> textEditor_;
    QPointer<QWidget> frame_;
    QPointer<QObject> controller_;
    QPointer<QObject> receiver_;
    Api api_;
    size_t frameStorageBytes_;
    size_t receiverStorageBytes_;
    bool multiLine_;
    bool injected_;
    bool ready_;
    int script_;
    int callbackDepth_;
    bool deferredResetPending_;
    QString actionText_;
    std::function<void(const QString &)> logger_;
    QTimer scriptRefresh_;
    QTimer deferredReset_;
};

#endif
