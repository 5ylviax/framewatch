#include "clips/clip_repair.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTest>

namespace {

QByteArray contents(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool makeClip(const QString& path)
{
    return QProcess::execute(QCoreApplication::applicationDirPath() + "/ffmpeg.exe",
        {"-nostdin", "-n", "-v", "error", "-f", "lavfi", "-i", "testsrc2=size=320x180:rate=24:duration=6",
         "-f", "lavfi", "-i", "sine=frequency=440:duration=6", "-c:v", "libx264", "-g", "24",
         "-pix_fmt", "yuv420p", "-c:a", "aac", "-movflags", "+faststart", path}) == 0;
}

} // namespace

class ClipRepairTest : public QObject
{
    Q_OBJECT

private slots:
    void checkAndExport_data()
    {
        QTest::addColumn<ClipRepair::Encoder>("encoder");
        QTest::addColumn<bool>("verify");
        QTest::addColumn<ClipRepair::Quality>("quality");
        QTest::addColumn<bool>("manual");
        using Quality = ClipRepair::Quality;
        for (auto quality : {Quality::Fastest, Quality::Balanced, Quality::Best}) {
            const auto name = ClipRepair::qualityName(quality).toLatin1();
            for (bool manual : {false, true}) {
                const auto suffix = name + (manual ? "-vbr" : "-auto");
                QTest::newRow("automatic-" + suffix) << ClipRepair::Encoder::Auto << false << quality << manual;
                QTest::newRow("cpu-" + suffix) << ClipRepair::Encoder::Cpu << true << quality << manual;
                QTest::newRow("nvidia-" + suffix) << ClipRepair::Encoder::Nvidia << false << quality << manual;
                QTest::newRow("nvidia-hevc-" + suffix) << ClipRepair::Encoder::NvidiaHevc << true << quality << manual;
            }
        }
    }

    void checkAndExport()
    {
        QFETCH(ClipRepair::Encoder, encoder);
        QFETCH(bool, verify);
        QFETCH(ClipRepair::Quality, quality);
        QFETCH(bool, manual);
        QTemporaryDir dir;
        const auto path = dir.filePath("source.mp4");
        QVERIFY(makeClip(path));
        const auto original = contents(path);
        ClipRepair probe(QFileInfo(path), 6000);
        QSignalSpy checked(&probe, &ClipRepair::finished);
        probe.checkRecovery();
        QTRY_COMPARE_WITH_TIMEOUT(checked.count(), 1, 20000);
        QVERIFY(probe.errorString().isEmpty());
        QVERIFY(probe.outputPath().isEmpty());

        ClipRepair cut(QFileInfo(path), 6000);
        QSignalSpy done(&cut, &ClipRepair::finished);
        bool checkedOutput = false;
        connect(&cut, &ClipRepair::progress, this, [&](const QString& stage, int) {
            if (stage.startsWith("Checking"))
                checkedOutput = true;
        });
        const auto rates = manual ? ClipBitrates{1500, 2500, 128} : ClipBitrates{};
        cut.exportRange(1250, 2750, dir.filePath("Clips"), encoder, verify, quality, rates);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
        const bool hevc = encoder == ClipRepair::Encoder::NvidiaHevc;
        if ((encoder == ClipRepair::Encoder::Nvidia || hevc) && cut.outputPath().isEmpty()) {
            if (QProcess::execute(QCoreApplication::applicationDirPath() + "/ffmpeg.exe",
                {"-v", "error", "-i", path, "-frames:v", "1", "-c:v", hevc ? "hevc_nvenc" : "h264_nvenc",
                 "-f", "null", "-"}) != 0)
                QSKIP("NVENC unavailable");
        }
        QCOMPARE(checkedOutput, verify);
        QCOMPARE(cut.rateControl() == "VBR", manual);
        QVERIFY(!cut.presetName().isEmpty());
        QVERIFY(cut.outputTimeMs() > 0);
        QVERIFY(!cut.exportTime().isEmpty());
        QCOMPARE(ClipRepair::readExportTime(cut.outputPath()), cut.exportTime());
        QVERIFY(ClipRepair::readExportTime(path).isEmpty());
        if (hevc) {
            QCOMPARE(cut.encoderName(), QString("NVIDIA NVENC (H.265 / HEVC)"));
            QVERIFY(contents(cut.outputPath()).contains("hvc1"));
        }
        if (encoder == ClipRepair::Encoder::Cpu)
            QCOMPARE(cut.encoderName(), QString("CPU x264"));
        qInfo() << cut.encoderName();
        QVERIFY2(!cut.outputPath().isEmpty(), qPrintable(cut.errorString()));
        QProcess decode;
        decode.start(QCoreApplication::applicationDirPath() + "/ffmpeg.exe",
                     {"-v", "error", "-progress", "pipe:1", "-i", cut.outputPath(),
                      "-map", "0:v", "-map", "0:a", "-f", "null", "-"});
        QVERIFY(decode.waitForFinished());
        QCOMPARE(decode.exitCode(), 0);
        QVERIFY(decode.readAllStandardOutput().contains("frame=36"));
        ClipRepair invalid(QFileInfo(path), 6000);
        invalid.exportRange(2000, 1000, dir.filePath("Clips"));
        QVERIFY(!invalid.errorString().isEmpty());
        QCOMPARE(contents(path), original);
    }

    void preserveOriginalAndPreviousCopies()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("round 1.mp4");
        QVERIFY(makeClip(path));
        const auto original = contents(path);
        const auto previous = dir.filePath("round 1_repaired.mp4");
        QVERIFY(QFile::copy(path, previous));

        ClipRepair job(QFileInfo(path), 6000);
        QSignalSpy done(&job, &ClipRepair::finished);
        QSignalSpy progress(&job, &ClipRepair::progress);
        job.start();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
        QVERIFY2(job.errorString().isEmpty(), qPrintable(job.errorString()));
        QVERIFY(!job.reencoded());
        QVERIFY(progress.count() >= 4);
        QCOMPARE(job.outputPath(), dir.filePath("round 1_repaired_2.mp4"));
        ClipRepair custom(QFileInfo(path), 6000);
        QSignalSpy saved(&custom, &ClipRepair::finished);
        custom.start(dir.filePath("Custom Videos"));
        QTRY_COMPARE_WITH_TIMEOUT(saved.count(), 1, 20000);
        QCOMPARE(custom.outputPath(), dir.filePath("Custom Videos/round 1_repaired.mp4"));
        QVERIFY(QFileInfo(custom.outputPath()).size() > 0);
        QVERIFY(!custom.reencoded());
        QVERIFY(QFileInfo(job.outputPath()).size() > 0);
        QCOMPARE(contents(previous), original);
        QCOMPARE(contents(path), original);
    }

    void recoverDamagedFrames()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("damaged.mp4");
        QVERIFY(makeClip(path));
        // Damage several packets in the middle, keeping the MP4 index readable.
        QFile clip(path);
        QVERIFY(clip.open(QIODevice::ReadWrite));
        QVERIFY(clip.seek(clip.size() * 2 / 5));
        QCOMPARE(clip.write(QByteArray(1800, '\0')), 1800);
        clip.close();
        const auto damaged = contents(path);

        ClipRepair job(QFileInfo(path), 0);
        QSignalSpy done(&job, &ClipRepair::finished);
        job.start();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
        QVERIFY2(job.errorString().isEmpty(), qPrintable(job.errorString()));
        QVERIFY(job.reencoded());
        QCOMPARE(contents(path), damaged);
        QCOMPARE(job.outputPath(), dir.filePath("damaged_repaired.mp4"));
        // Independently require both a video stream and an audio stream.
        QCOMPARE(QProcess::execute(QCoreApplication::applicationDirPath() + "/ffmpeg.exe",
            {"-v", "error", "-xerror", "-i", job.outputPath(), "-map", "0:v", "-map", "0:a",
             "-f", "null", "-"}), 0);
    }

    void rejectUnrecoverableFiles()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("broken.mp4");
        for (const QByteArray& data : {QByteArray(), QByteArray("not a video")}) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(data);
            file.close();
            {
                ClipRepair job(QFileInfo(path), 0);
                QSignalSpy done(&job, &ClipRepair::finished);
                job.start();
                QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
                QVERIFY(!job.errorString().isEmpty());
                QVERIFY(job.outputPath().isEmpty());
            }
            QCOMPARE(contents(path), data);
            QCOMPARE(QDir(dir.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
                     QStringList{"broken.mp4"});
        }
    }

    void cancelDuringRepair()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("cancel.mp4");
        QVERIFY(makeClip(path));
        const auto original = contents(path);
        {
            ClipRepair job(QFileInfo(path), 6000);
            job.start();
        }
        QCOMPARE(contents(path), original);
        QCOMPARE(QDir(dir.path()).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot),
                 QStringList{"cancel.mp4"});
    }
};

QTEST_GUILESS_MAIN(ClipRepairTest)
#include "clip_repair_test.moc"
