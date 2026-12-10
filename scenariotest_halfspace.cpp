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
    gl->stopAllTimers();
    m_mw->m_latticeCheck->setChecked(true);
    wait(300);

    gl->setProjectionMode(GLWidget::Ortho4D);
    shot(QStringLiteral("halfspace-ortho"));
    gl->setProjectionMode(GLWidget::PerspectiveWide4D);
    const QImage half = shot(QStringLiteral("halfspace-view"));
    check(gl->curvedView() == GLWidget::CurvedView::HalfSpace && !half.isNull(),
          QStringLiteral("scena H3 nel semispazio: la vista HalfSpace"));
    gl->setProjectionMode(GLWidget::Perspective4D);
    m_mw->updateProjectionButtonText();
}
