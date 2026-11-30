#pragma once
// "Open with LinguaPDF" while LinguaPDF runs: the new process hands its PDFs to the running one,
// which shows them as tabs, and exits (docs/ARCHITECTURE.md "标签页与多窗口"). Started without
// files, a process is a separate instance of its own (two apps side by side); one live instance
// at a time receives files — the first, or after it quits, the next one activated.
// Local socket per user and data folder; UI thread only.
#include <QObject>
#include <QStringList>

class QLocalServer;

class SingleInstance : public QObject {
    Q_OBJECT
public:
    // What the new process asks for: PDFs to open and/or a new window (taskbar jump list task).
    struct Request {
        QStringList files;
        bool newWindow = false;
        bool isEmpty() const { return files.isEmpty() && !newWindow; }
    };
    explicit SingleInstance(QString name, QObject* parent = nullptr);
    ~SingleInstance() override;
    // Per user and data folder (LANGLERN_WORKSPACE_DIR gives a test its own group).
    static QString defaultName();
    // Hands `files` to the receiving instance. True once it confirmed; false when there is none
    // (or it did not answer in time), and the caller opens them itself.
    static bool forward(const QString& name, const Request& request, int timeoutMs = 1500);
    // Becomes the receiving instance unless a live one exists. Clears a stale socket left behind
    // by a crashed instance. Cheap to call again (e.g. on every activation).
    bool listen();
    bool listening() const;
    static QByteArray encode(const Request& request);
    static Request decode(const QByteArray& message); // empty for anything malformed
signals:
    void filesReceived(const QStringList& files);
    void newWindowRequested();
private:
    QString name_;
    QLocalServer* server_ = nullptr;
};
