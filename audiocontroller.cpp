#include "audiocontroller.h"
#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "synthesizer.h"

#include <QRegularExpression>
#include <QUrl>
#include <QFile>
#include <QFileInfo>
#include <QDebug>
#include <algorithm>

// I due tag dell'audio, per playFromScript, validateScript e containsAudio.
static const QRegularExpression &musicTagRe()
{
    static const QRegularExpression re(R"(^\s*//MUSIC:\s*(.*)$)", QRegularExpression::MultilineOption);
    return re;
}

static const QRegularExpression &soundBlockRe()
{
    static const QRegularExpression re(R"(//SOUND_BEGIN(.*?)//SOUND_END)", QRegularExpression::DotMatchesEverythingOption);
    return re;
}

QString AudioController::musicPathOf(const QString &scriptCode)
{
    const QRegularExpressionMatch m = musicTagRe().match(scriptCode);
    return m.hasMatch() ? m.captured(1).trimmed() : QString();
}

bool AudioController::containsAudio(const QString &scriptCode)
{
    if (musicTagRe().match(scriptCode).hasMatch()) return true;
    const QRegularExpressionMatch m = soundBlockRe().match(scriptCode);
    return m.hasMatch() && !m.captured(1).trimmed().isEmpty();
}

AudioController::AudioController(MainWindow *parent)
    : QObject(parent), m_mainWindow(parent)
{
    m_player = new QMediaPlayer(this);
    m_audioOutput = new QAudioOutput(this);
    m_player->setAudioOutput(m_audioOutput);
    m_audioOutput->setVolume(0.5);
    m_player->setLoops(QMediaPlayer::Infinite);
    connect(m_player, &QMediaPlayer::playbackStateChanged, this, &AudioController::playingChanged);

    m_synth = new Synthesizer(m_mainWindow);
}

bool AudioController::playMusic(const QString &filePath)
{
    // File assente: si torna false e sara' il chiamante ad avvisare. Prima qui
    // c'era un return muto e il record partiva silenzioso senza dire nulla --
    // a differenza delle IMMAGINI mancanti, che hanno sempre avuto il loro
    // popup. Non basta exists(): sotto sandbox un file puo' esistere ed essere
    // illeggibile (stessa ragione di TextureCode::resolveImagePath).
    QFileInfo fi(filePath);
    if (!fi.exists() || !fi.isFile() || !fi.isReadable()) return false;

    if (m_player->playbackState() == QMediaPlayer::PlayingState) {
        m_player->stop();
    }

    m_player->setSource(QUrl::fromLocalFile(filePath));
    m_player->setLoops(QMediaPlayer::Infinite);
    m_player->play();
    return true;
}

void AudioController::stopAll()
{
    if (m_player && m_player->playbackState() != QMediaPlayer::StoppedState) {
        m_player->stop();
    }
    if (m_synth && m_synth->isOpen()) {
        m_synth->stop();
        emit playingChanged();
    }

    // Aggiorna la UI della MainWindow se siamo nella tab del suono
    if (m_mainWindow->ui->btnRunCurrentScript && m_mainWindow->m_currentScriptMode == MainWindow::ScriptModeSound) {
        m_mainWindow->ui->btnRunCurrentScript->setText("Run Sound");
    }
}

bool AudioController::isPlaying() const
{
    bool playing = false;
    if (m_synth && m_synth->isOpen()) playing = true;
    if (m_player && m_player->playbackState() == QMediaPlayer::PlayingState) playing = true;
    return playing;
}

bool AudioController::playFromScript(const QString &scriptCode, QString *outError)
{
    if (scriptCode.trimmed().isEmpty()) return true; // niente da suonare: non è un errore

    // 1. MUSICA MP3/WAV
    QRegularExpressionMatch musicMatch = musicTagRe().match(scriptCode);
    if (musicMatch.hasMatch()) {
        if (m_synth) m_synth->stop();
        QString newMusicPath = musicMatch.captured(1).trimmed();
        QString currentPlaying = (m_player->playbackState() == QMediaPlayer::PlayingState) ? m_player->source().toLocalFile() : "";
        if (currentPlaying != newMusicPath) {
            if (!playMusic(newMusicPath)) {
                // File audio mancante: non e' un errore di SINTASSI, quindi si
                // distingue col prefisso, che il chiamante riconosce per
                // mostrare l'avviso giusto (e non un "Syntax Error").
                if (outError) *outError = "MISSING_FILE|" + newMusicPath;
                if (m_mainWindow->m_currentScriptMode == MainWindow::ScriptModeSound) {
                    m_mainWindow->ui->btnRunCurrentScript->setText("Run Sound");
                }
                return false;
            }
        }
        if (m_mainWindow->m_currentScriptMode == MainWindow::ScriptModeSound) {
            m_mainWindow->ui->btnRunCurrentScript->setText("Stop Sound");
        }
        return true;
    }

    // 2. SCRIPT AUDIO GPU
    QRegularExpressionMatch blockMatch = soundBlockRe().match(scriptCode);
    if (blockMatch.hasMatch()) {
        QString glslCode = blockMatch.captured(1).trimmed();
        if (!glslCode.isEmpty()) {
            if (m_player) m_player->stop();
            if (m_synth) m_synth->stop();
            m_synth->setRhi(m_mainWindow->ui->glWidget->getRhi());

            if (m_synth->updateScript(glslCode, false)) {
                m_synth->start();
                emit playingChanged();
                if (m_mainWindow->m_currentScriptMode == MainWindow::ScriptModeSound) {
                    m_mainWindow->ui->btnRunCurrentScript->setText("Stop Sound");
                }
                return true;
            } else {
                if (outError) *outError = m_synth->lastError();
                if (m_mainWindow->m_currentScriptMode == MainWindow::ScriptModeSound) {
                    m_mainWindow->ui->btnRunCurrentScript->setText("Run Sound");
                }
                return false; // errore di compilazione audio
            }
        }
    }

    // 3. NESSUN TAG: ferma tutto
    stopAll();
    return true;
}

bool AudioController::validateScript(const QString &scriptCode, QString *outError)
{
    if (scriptCode.trimmed().isEmpty()) return true;

    // La musica MP3/WAV non si compila: niente da validare qui.
    if (musicTagRe().match(scriptCode).hasMatch()) return true;

    // Script audio GPU: compila SENZA suonare (updateScript non avvia l'audio).
    QRegularExpressionMatch blockMatch = soundBlockRe().match(scriptCode);
    if (blockMatch.hasMatch()) {
        QString glslCode = blockMatch.captured(1).trimmed();
        if (!glslCode.isEmpty()) {
            m_synth->setRhi(m_mainWindow->ui->glWidget->getRhi());
            if (!m_synth->updateScript(glslCode, false)) {
                if (outError) *outError = m_synth->lastError();
                return false;
            }
        }
    }
    return true; // nessun tag o compilazione ok
}

bool AudioController::saveSynthToRawFile(const QString &filePath, int durationSeconds)
{
    if (m_synth) {
        return m_synth->saveToRawFile(filePath, durationSeconds);
    }
    return false;
}

bool AudioController::synthReady() const
{
    return m_synth && m_synth->isReady();
}

QByteArray AudioController::readSynth(qint64 from, int frames)
{
    const qsizetype samples = qsizetype(frames) * 2;
    QByteArray out(samples * qsizetype(sizeof(float)), '\0');
    float *pcm = reinterpret_cast<float *>(out.data());
    if (m_synth && m_synth->render(int(from), frames, pcm))
        for (qsizetype k = 0; k < samples; ++k) pcm[k] = std::clamp(pcm[k], -1.0f, 1.0f);
    return out;
}
