#include "clips/clip_repair.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QtEndian>

namespace {
const QByteArray timePrefix("Framewatch export time: ");
const QByteArray timeSlot("__FRAMEWATCH_TIME__");

// FFmpeg writes the MP4 comment near the end of its trailing movie box.
// Match the exact comment and data box headers before reading or updating it.
qint64 timeOffset(QFile& file)
{
    const auto start = qMax(0LL, file.size() - 65536);
    if (!file.seek(start))
        return -1;
    const auto tail = file.read(65536);
    const auto pos = tail.lastIndexOf(timePrefix);
    const auto size = timePrefix.size() + timeSlot.size();
    if (pos < 24 || pos + size > tail.size()
        || tail.mid(pos - 20, 4) != QByteArray::fromHex("a9636d74")
        || tail.mid(pos - 12, 12) != QByteArray::fromHex("646174610000000100000000")
        || qFromBigEndian<quint32>(tail.constData() + pos - 24) != size + 24
        || qFromBigEndian<quint32>(tail.constData() + pos - 16) != size + 16)
        return -1;
    return start + pos + timePrefix.size();
}

bool stampTime(const QString& path, const QString& duration)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly))
        return false;
    const auto offset = timeOffset(file);
    const auto value = duration.toLatin1().leftJustified(timeSlot.size());
    return offset >= 0 && value.size() == timeSlot.size() && file.seek(offset)
        && file.read(timeSlot.size()) == timeSlot && file.seek(offset)
        && file.write(value) == value.size() && file.flush();
}
}

QString ClipRepair::readExportTime(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const auto offset = timeOffset(file);
    if (offset < 0 || !file.seek(offset))
        return {};
    const auto value = file.read(timeSlot.size()).trimmed();
    if (!value.endsWith(" s"))
        return {};
    bool valid = false;
    const double seconds = value.chopped(2).toDouble(&valid);
    return valid && seconds >= 0 ? QString::fromLatin1(value) : QString();
}

ClipRepair::ClipRepair(const QFileInfo& source, qint64 durationMs)
    : m_source(source),
      m_durationMs(durationMs)
{
    m_process.setProgram(QCoreApplication::applicationDirPath() + "/ffmpeg.exe");
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &ClipRepair::readProgress);
    connect(&m_process, &QProcess::readyReadStandardError, this, &ClipRepair::readErrors);
    connect(&m_process, &QProcess::finished, this, &ClipRepair::stepFinished);
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            fail("Couldn't start FFmpeg. Check that ffmpeg.exe is installed beside Framewatch.exe.");
    });
}

ClipRepair::~ClipRepair()
{
    // A cancelled process must never trigger the next step or publish its output.
    m_process.disconnect(this);
    if (m_process.state() != QProcess::NotRunning) {
        m_process.kill();
        m_process.waitForFinished();
    }
}

void ClipRepair::start(const QString& repairFolder)
{
    if (!m_source.isFile() || !m_source.isReadable())
        return fail("The original clip is missing or can't be read.");
    if (m_source.size() == 0)
        return fail("This file is empty. There are no video frames to recover.");
    if (m_check)
        return run(Method::Software);
    const QString folder = m_folder.isEmpty() ? repairFolder : m_folder;
    m_destination = folder.isEmpty() ? m_source.absoluteDir() : QDir(folder);
    if (!m_destination.mkpath("."))
        return fail("Couldn't create the output folder.");
    m_work = QTemporaryDir(m_destination.filePath(".framewatch-XXXXXX"));
    if (!m_work.isValid())
        return fail("Couldn't create temporary files in the output folder.");

    if (m_folder.isEmpty())
        return run(Method::Remux);
    run(m_encoder == Encoder::Cpu ? Method::Software : Method::Nvenc);
}

void ClipRepair::checkRecovery()
{
    m_check = true;
    start();
}

QString ClipRepair::encoderName() const
{
    if (m_encoder == Encoder::NvidiaHevc)
        return "NVIDIA NVENC (H.265 / HEVC)";
    if (m_method == Method::Nvenc)
        return "NVIDIA NVENC (H.264)";
    if (m_encoder == Encoder::Auto && !m_folder.isEmpty())
        return "CPU x264 (NVIDIA attempt failed)";
    return "CPU x264";
}

QString ClipRepair::qualityName(Quality quality)
{
    switch (quality) {
    case Quality::Fastest: return "Fastest";
    case Quality::Best: return "Best quality";
    default: return "Balanced";
    }
}

void ClipRepair::exportRange(qint64 startMs, qint64 endMs, const QString& folder,
                             Encoder encoder, bool verify, Quality quality, ClipBitrates rates)
{
    if (folder.isEmpty() || startMs < 0 || endMs <= startMs || endMs > m_durationMs)
        return fail("Choose a valid start and end within the video.");
    if (rates.videoKbps < 0 || rates.peakKbps < rates.videoKbps || rates.peakKbps > 500000
        || rates.audioKbps < 32 || rates.audioKbps > 320)
        return fail("Check the video and audio bitrates in Settings.");
    m_exportTimer.start();
    m_rates = rates;
    m_folder = folder;
    m_encoder = encoder;
    m_quality = quality;
    m_verifyExport = verify;
    m_startMs = startMs;
    m_durationMs = m_lengthMs = endMs - startMs;
    start();
}

void ClipRepair::run(Method method, bool verify)
{
    m_method = method;
    m_verifying = verify;
    m_frames = 0;
    m_timeMs = 0;
    m_log.clear();

    // Pass local paths as individual arguments. Never allow a playlist or network input.
    QStringList args{"-nostdin", "-n", "-hide_banner", "-v", "error", "-nostats",
                     "-progress", "pipe:1", "-abort_on", "empty_output_stream",
                     "-protocol_whitelist", "file",
                     "-format_whitelist", "mov,mp4,m4a,3gp,3g2,mj2,matroska,webm"};
    if (verify) {
        args << "-xerror" << "-err_detect" << "explode" << "-i" << m_candidate;
    } else {
        args << "-fflags" << "+genpts+discardcorrupt";
        if (!m_folder.isEmpty())
            args << "-ss" << QString::number(m_startMs) + "ms" << "-xerror";
        else if (method != Method::Remux)
            args << "-err_detect" << "ignore_err";
        args << "-i" << m_source.absoluteFilePath();
    }

    // Require a real video stream (not cover art) and keep all available audio tracks.
    args << "-map" << "0:V:0";
    if (m_check) {
        m_stage = "Looking for a decodable video frame...";
        args << "-frames:v" << "1" << "-f" << "null" << "-";
        emit progress(m_stage, -1);
        m_process.start(m_process.program(), args);
        return;
    }
    args << "-map" << "0:a?";
    if (verify) {
        m_stage = "Checking the output video and audio...";
        // Decode the entire candidate. A successful container copy can still contain bad frames.
        args << "-f" << "null" << "-";
    } else if (method == Method::Remux) {
        m_stage = "Rebuilding the video container without re-encoding...";
        m_candidate = m_work.filePath("copy." + m_source.suffix().toLower());
        args << "-c" << "copy" << m_candidate;
    } else {
        m_candidate = m_work.filePath("recovered.mp4");
        if (!m_folder.isEmpty()) {
            args << "-t" << QString::number(m_lengthMs) + "ms";
            // Reserve a fixed-width field so the final time needs no second encode or file copy.
            args << "-metadata" << "comment=" + QString::fromLatin1(timePrefix + timeSlot);
        }
        // Lower CQ and CRF values request higher visual quality.
        const bool fast = m_quality == Quality::Fastest;
        const bool best = m_quality == Quality::Best;
        const QString target = fast ? "28" : best ? "16" : "20";
        if (method == Method::Nvenc) {
            m_stage = "Recovering frames with NVIDIA NVENC...";
            const bool hevc = m_encoder == Encoder::NvidiaHevc;
            m_preset = m_folder.isEmpty() ? "p4" : fast ? "p1" : best ? "p7" : "p2";
            args << "-c:v" << (hevc ? "hevc_nvenc" : "h264_nvenc")
                 << "-preset" << m_preset << "-rc" << "vbr";
            if (!m_rates.videoKbps)
                args << "-cq" << target << "-b:v" << "0";
            if (hevc)
                args << "-tag:v" << "hvc1";
        } else {
            m_stage = "Recovering frames with the CPU...";
            m_preset = fast ? "ultrafast" : best ? "slow" : "veryfast";
            args << "-c:v" << "libx264" << "-preset" << m_preset;
            if (!m_rates.videoKbps)
                args << "-crf" << target;
        }
        m_rateControl = m_rates.videoKbps ? QString("VBR") :
                        (method == Method::Nvenc ? "CQ " : "CRF ") + target;
        if (m_rates.videoKbps)
            args << "-b:v" << QString::number(m_rates.videoKbps) + "k"
                 << "-maxrate:v" << QString::number(m_rates.peakKbps) + "k"
                 << "-bufsize:v" << QString::number(2 * m_rates.peakKbps) + "k";
        if (!m_folder.isEmpty())
            m_stage = "Exporting with " + encoderName() + " / " + qualityName(m_quality);
        args << "-vf" << "pad=ceil(iw/2)*2:ceil(ih/2)*2" << "-pix_fmt" << "yuv420p"
             << "-fps_mode" << "vfr" << "-c:a" << "aac" << "-b:a"
             << QString::number(m_rates.audioKbps) + "k" << m_candidate;
    }

    emit progress(m_stage, m_durationMs > 0 ? 0 : -1);
    m_process.setArguments(args);
    m_process.start();
}

void ClipRepair::readProgress()
{
    while (m_process.canReadLine()) {
        const QByteArray line = m_process.readLine().trimmed();
        if (line.startsWith("frame=")) {
            m_frames = line.mid(6).toLongLong();
        } else if (line.startsWith("out_time_us=")) {
            m_timeMs = line.mid(12).toLongLong() / 1000;
            if (m_durationMs > 0)
                emit progress(m_stage, int(qBound(0LL, m_timeMs * 100 / m_durationMs, 99LL)));
        }
    }
}

void ClipRepair::readErrors()
{
    // Badly damaged recordings can generate thousands of decoder messages.
    m_log = (m_log + m_process.readAllStandardError()).right(2048);
}

void ClipRepair::stepFinished(int exitCode, QProcess::ExitStatus status)
{
    readProgress();
    readErrors();
    const bool ok = status == QProcess::NormalExit && exitCode == 0 && m_frames > 0
                 && (!m_verifying || m_log.trimmed().isEmpty());
    if (ok && m_check)
        return emit finished();
    if (ok && (m_verifying || (!m_folder.isEmpty() && !m_verifyExport)))
        return publish();
    if (ok) {
        if (m_timeMs > 0)
            m_durationMs = m_timeMs;
        return run(m_method, true);
    }

    if (m_log.contains("No space left on device"))
        return fail("There isn't enough free space to save the video.");
    if (m_log.contains("moov atom not found"))
        return fail("The recording is missing its MP4 index. FFmpeg couldn't open it for repair.");
    if (m_check)
        return fail("FFmpeg couldn't decode a video frame. Recovery with Framewatch is unlikely.");
    if (!m_folder.isEmpty()) {
        if (m_verifying)
            return fail("The exported video failed verification.");
        if (m_method == Method::Nvenc && m_encoder == Encoder::Auto) {
            if (QFile::exists(m_candidate) && !QFile::remove(m_candidate))
                return fail("Couldn't clear the temporary file for the CPU retry.");
            return run(Method::Software);
        }
        if (m_method == Method::Nvenc)
            return fail("NVIDIA export failed. Try Auto or CPU in Settings > Clip Export.");
        return fail("Couldn't export this section. Check the source video and available disk space.");
    }
    if (m_method != Method::Software) {
        QFile::remove(m_candidate);   // only a temporary file owned by this job
        return run(m_method == Method::Remux ? Method::Nvenc : Method::Software);
    }
    fail("Couldn't recover a playable video. The recording may be incomplete or too badly damaged.");
}

void ClipRepair::publish()
{
    if (!m_folder.isEmpty()) {
        m_exportTime = QString::number(m_exportTimer.elapsed() / 1000.0, 'f', 3) + " s";
        if (!stampTime(m_candidate, m_exportTime))
            return fail("Couldn't write the export time to the temporary MP4.");
    }
    const QString base = m_folder.isEmpty()
        ? m_destination.filePath(m_source.completeBaseName() + "_repaired")
        : m_destination.filePath(m_source.completeBaseName() + "_" + QString::number(m_startMs)
                                  + "-" + QString::number(m_startMs + m_lengthMs) + "ms");
    const QString ext = "." + QFileInfo(m_candidate).suffix();
    QString path = base + ext;
    for (int n = 2; QFileInfo::exists(path); ++n)
        path = base + "_" + QString::number(n) + ext;

    // Rename only after verification. QFile refuses to replace an existing destination.
    if (!QFile::rename(m_candidate, path))
        return fail("Couldn't save the copy in the output folder.");
    m_outputPath = path;
    emit finished();
}

void ClipRepair::fail(const QString& message)
{
    m_error = message;
    emit finished();
}
