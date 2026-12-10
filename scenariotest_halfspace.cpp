// Scenari del SEMISPAZIO DI H3 (Projection, il terzo posto nelle scene H3;
// decisione dell'utente, 2026-12-10): il modello del semispazio superiore di
// Poincare' visto da sopra, di sbieco (GLWidget::halfSpaceProjection). Da sola:
// --scenario-only half-space.
#include "scenariotest.h"

#include "mainwindow.h"
#include "mainwindow_p.h"
#include "ui_mainwindow.h"
#include "glwidget.h"

#include <QImage>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <cmath>

void ScenarioTest::runHalfSpaceScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    using Space = MainWindow::SceneSpace;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Semispazio di H3: il terzo posto di Projection nelle scene H3 (il modello del "
                                  "semispazio superiore, visto da sopra di sbieco) =="));
    const QString torusPath = shapePath(QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json"));
    if (torusPath.isEmpty()) {
        check(false, QStringLiteral("il toro non e' nella libreria"));
        return;
    }
    const auto shot = [&](const QString &file) {
        gl->update();
        wait(300);
        const QImage img = gl->grabFramebuffer().convertToFormat(QImage::Format_RGB32);
        img.save(m_outDir + QLatin1Char('/') + file + QStringLiteral(".png"));
        return img;
    };
    m_discardOnPrompt = true;
    m_mw->onNewSceneClicked();
    wait(300);
    m_discardOnPrompt = false;
    m_mw->startScene(Space::SpaceH3);
    m_mw->addShapeToScene(torusPath);
    wait(600);
    // Una sfera in ray marching accanto al toro.
    const QString rmPath = shapePath(QStringLiteral("surfaces/Implicit/3D/Sphere.json"));
    if (!rmPath.isEmpty()) {
        m_mw->addShapeToScene(rmPath);
        wait(600);
        m_mw->selectSceneObject(gl->objectCount() - 1);
        gl->setObjectPosition(QVector3D(2.5f, 0.0f, 0.0f));
        gl->setColor(0.2f, 0.4f, 1.0f);
    }
    gl->stopAllTimers();
    m_mw->m_latticeCheck->setChecked(true);
    m_mw->ui->radioBackground->click();
    wait(200);
    selectTexture(QStringLiteral("textures/Images/14.png"));
    m_mw->ui->radioSurface->click();
    wait(300);

    gl->setProjectionMode(GLWidget::Ortho4D);
    shot(QStringLiteral("halfspace-ortho"));
    gl->setProjectionMode(GLWidget::PerspectiveWide4D);
    const QImage half = shot(QStringLiteral("halfspace-view"));
    check(gl->curvedView() == GLWidget::CurvedView::HalfSpace && !half.isNull(),
          QStringLiteral("scena H3 nel semispazio: la vista HalfSpace"));

    // IL VOLUME: gas e stelle (Corona Glow and Stars, dal ramo Volumes), acceso
    // dal suo codice: qui conta il disegno, i gesti della Library li prova
    // scene-volume.
    QString volumeCode;
    for (const LibraryItem &it : m_mw->m_libraryManager.m_textures)
        if (it.isVolume && it.name == QLatin1String("Corona Glow and Stars"))
            volumeCode = it.textureCode.isEmpty() ? it.scriptCode : it.textureCode;
    if (!volumeCode.isEmpty()) {
        gl->setVolumeCode(volumeCode);
        gl->setVolumeEnabled(true);
        wait(300);
        m_mw->ui->radioSurface->click();
        wait(300);
        gl->setProjectionMode(GLWidget::Ortho4D);
        shot(QStringLiteral("halfspace-volume-ortho"));
        gl->setProjectionMode(GLWidget::PerspectiveWide4D);
        shot(QStringLiteral("halfspace-volume-view"));
        check(gl->volumeShown() && gl->volumeError().isEmpty(),
              QStringLiteral("scena H3 nel semispazio col volume: si disegna e compila (%1)").arg(gl->volumeError()));
    }
    gl->setProjectionMode(GLWidget::Perspective4D);
    m_mw->updateProjectionButtonText();
}
