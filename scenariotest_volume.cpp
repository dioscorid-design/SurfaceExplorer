// scenariotest_volume.cpp - Gli scenari del volume della scena (gas e polvere
// che riempiono lo spazio di una scena 3D, glwidget_volume.cpp): sezione
// "scene-volume" di ScenarioTest, in un file suo.
#include "scenariotest.h"

#include "mainwindow.h"
#include "mainwindow_p.h"
#include "ui_mainwindow.h"
#include "glwidget.h"

#include <QElapsedTimer>
#include <QImage>
#include <cmath>

void ScenarioTest::runSceneVolumeScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    using Space = MainWindow::SceneSpace;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Volume della scena: gas che riempie una scena 3D, oggetti immersi =="));
    const QString kTorus = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json");

    m_discardOnPrompt = true;
    m_mw->onNewSceneClicked();
    wait(300);
    m_discardOnPrompt = false;
    m_mw->startScene(Space::Space3D);
    wait(300);
    if (!buildSceneOn(false, kTorus)) return;
    gl->setVolumeEnabled(false);
    wait(300);

    const auto shot = [&](const QString &file) {
        wait(200);
        const QImage img = gl->grabFramebuffer();
        img.save(m_outDir + QLatin1Char('/') + file);
        return img;
    };
    // Il tempo di un fotogramma, in millisecondi (grab sincroni: render e lettura).
    const auto frameMs = [&](int frames) {
        gl->grabFramebuffer();
        QElapsedTimer timer;
        timer.start();
        for (int k = 0; k < frames; ++k) gl->grabFramebuffer();
        return double(timer.nsecsElapsed()) / 1e6 / frames;
    };
    const auto differing = [](const QImage &a, const QImage &b) {
        if (a.size() != b.size()) return -1;
        int n = 0;
        for (int y = 0; y < a.height(); y += 4)
            for (int x = 0; x < a.width(); x += 4)
                if (a.pixel(x, y) != b.pixel(x, y)) ++n;
        return n;
    };

    const QImage off = shot(QStringLiteral("scene-volume-off.png"));
    const double msOff = frameMs(20);
    gl->setVolumeEnabled(true);
    const QImage on = shot(QStringLiteral("scene-volume-on.png"));
    check(gl->volumeShown() && gl->volumeError().isEmpty(),
          QStringLiteral("volume di prova acceso in una scena 3D: si disegna, il codice compila (%1)")
              .arg(gl->volumeError()));
    const int changed = differing(off, on);
    check(changed > 100, QStringLiteral("col volume l'immagine cambia (%1 punti su %2)")
                             .arg(changed).arg((off.width() / 4) * (off.height() / 4)));
    const double msOn = frameMs(20);
    m_lines.append(QStringLiteral("   tempo per fotogramma (grab): senza volume %1 ms, col volume %2 ms, %3x%4 pixel, colonne di %5 px")
                       .arg(msOff, 0, 'f', 1).arg(msOn, 0, 'f', 1).arg(on.width()).arg(on.height())
                       .arg(gl->volumeTilePixels()));
    for (int px : { 2, 8 }) {
        gl->setVolumeTilePixels(px);
        shot(QStringLiteral("scene-volume-tile%1.png").arg(px));
        m_lines.append(QStringLiteral("   colonne di %1 px: %2 ms").arg(px).arg(frameMs(20), 0, 'f', 1));
    }
    gl->setVolumeTilePixels(4);

    // Dentro il gas: la camera avanza verso il toro.
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 12.0f));
    shot(QStringLiteral("scene-volume-far.png"));
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 2.5f));
    shot(QStringLiteral("scene-volume-near.png"));
    gl->setVolumeScale(0.3f);
    shot(QStringLiteral("scene-volume-scale03.png"));
    gl->setVolumeScale(1.0f);

    // Spento: torna l'immagine di prima.
    gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
    gl->setVolumeEnabled(false);
    const QImage back = shot(QStringLiteral("scene-volume-off-again.png"));
    check(!gl->volumeShown(), QStringLiteral("volume spento: non si disegna"));
    Q_UNUSED(back);
}
