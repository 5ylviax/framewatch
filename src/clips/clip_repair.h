#pragma once

#include <QFileInfo>
#include <QElapsedTimer>
#include <QDir>
#include <QProcess>
#include <QTemporaryDir>

struct ClipBitrates
{
    int videoKbps = 0; // zero selects CQ or CRF
    int peakKbps = 0;
    int audioKbps = 192;
};

// Destroying the job cancels FFmpeg and removes unfinished files.
class ClipRepair : public QObject
{
    Q_OBJECT

public:
    ClipRepair(const QFileInfo& source, qint64 durationMs);
    ~ClipRepair() override;

    void start(const QString& repairFolder = {});
    void checkRecovery();
    enum class Encoder { Auto, Nvidia, Cpu, NvidiaHevc };
    Q_ENUM(Encoder)
    enum class Quality { Balanced, Fastest, Best };
    Q_ENUM(Quality)
    static QString qualityName(Quality quality);
    void exportRange(qint64 startMs, qint64 endMs, const QString& folder,
                     Encoder encoder = Encoder::Auto, bool verify = false,
                     Quality quality = Quality::Balanced, ClipBitrates rates = {});
    QString encoderName() const;
    QString presetName() const { return m_preset; }
    QString rateControl() const { return m_rateControl; }
    qint64 outputTimeMs() const { return m_timeMs; }
    QString exportTime() const { return m_exportTime; }
    static QString readExportTime(const QString& path);
    QString outputPath() const { return m_outputPath; }
    QString errorString() const { return m_error; }
    bool reencoded() const { return m_method != Method::Remux; }

signals:
    void progress(const QString& stage, int percent);   // -1 when duration is unknown
    void finished();

private:
    enum class Method { Remux, Nvenc, Software };
    void run(Method method, bool verify = false);
    void readProgress();
    void readErrors();
    void stepFinished(int exitCode, QProcess::ExitStatus status);
    void publish();
    void fail(const QString& message);

    QFileInfo m_source;
    QElapsedTimer m_exportTimer;
    QString m_exportTime;
    bool m_check = false;
    QString m_folder;
    QDir m_destination;
    Encoder m_encoder = Encoder::Auto;
    Quality m_quality = Quality::Balanced;
    ClipBitrates m_rates;
    QString m_preset;
    QString m_rateControl;
    bool m_verifyExport = false;
    qint64 m_startMs = 0;
    qint64 m_lengthMs = 0;
    qint64 m_durationMs;
    QTemporaryDir m_work;
    QProcess m_process;
    Method m_method = Method::Remux;
    bool m_verifying = false;
    QString m_stage;
    QString m_candidate;
    QString m_outputPath;
    QString m_error;
    QByteArray m_log;
    qint64 m_frames = 0;
    qint64 m_timeMs = 0;
};
