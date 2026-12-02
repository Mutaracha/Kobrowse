#ifndef KOBROWSE_NATIVE_KEYBOARD_H
#define KOBROWSE_NATIVE_KEYBOARD_H

#include <QObject>
#include <QPointer>
#include <QLineEdit>
#include <QWidget>
#include <QLocale>
#include <QTimer>
#include <functional>
#include <cstddef>

// Opaque Nickel enum passed through the runtime-resolved keyboard API.
enum KeyboardScript : int;

// Kobrowse-owned lifecycle adapter for Nickel's private search keyboard.
class NativeKeyboard : public QObject {
    Q_OBJECT
public:
    struct Api {
        void (*constructFrame)(void *, QWidget *);
        void (*destroyFrame)(QWidget *);
        QObject *(*createController)(QWidget *, int, const QLocale &);
        void (*constructReceiver)(void *, QLineEdit *, bool);
        void (*setReceiver)(QObject *, QObject *, bool);
        void (*setActionText)(QObject *, const QString &);
        Api();
        bool complete() const;
    };

    NativeKeyboard(QWidget *host, QLineEdit *editor);
    // Isolated tests inject fake Qt objects; this constructor is not for Nickel.
    NativeKeyboard(QWidget *host, QLineEdit *editor, const Api &api,
                   size_t frameStorageBytes, size_t receiverStorageBytes);
    ~NativeKeyboard() override;

    bool showKeyboard();
    void hideKeyboard();
    void place();
    void setActionText(const QString &text) { actionText_ = text; }
    bool owns(QWidget *widget) const;

    std::function<void()> submitted;
    std::function<void(int)> heightChanged;

private slots:
    void commit();
    void changeScript(KeyboardScript script);
    void refreshAfterScriptChange();

private:
    bool prerequisitesMet() const;
    bool constructHostFrame();
    bool attachController();
    void reset();

    QPointer<QWidget> host_;
    QPointer<QLineEdit> editor_;
    QPointer<QWidget> frame_;
    QPointer<QObject> controller_;
    QPointer<QObject> receiver_;
    Api api_;
    size_t frameStorageBytes_;
    size_t receiverStorageBytes_;
    bool injected_;
    bool ready_;
    int script_;
    QString actionText_;
    QTimer scriptRefresh_;
};

#endif
