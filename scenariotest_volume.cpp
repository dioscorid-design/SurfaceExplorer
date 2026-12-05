// scenariotest_volume.cpp - Gli scenari del volume della scena (gas e polvere
// che riempiono lo spazio di una scena 3D, glwidget_volume.cpp e
// mainwindow_volume.cpp): sezione "scene-volume" di ScenarioTest, in un file suo.
#include "scenariotest.h"

#include "mainwindow.h"
#include "mainwindow_p.h"
#include "ui_mainwindow.h"
#include "glwidget.h"
#include "presetserializer.h"

#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <cmath>

void ScenarioTest::runSceneVolumeScenarios()
{
    GLWidget *gl = m_mw->ui->glWidget;
    Ui::MainWindow *ui = m_mw->ui;
    using Space = MainWindow::SceneSpace;
    m_lines.append(QString());
    m_lines.append(QStringLiteral("== Volume della scena: gas che riempie una scena 3D, oggetti immersi; il bersaglio "
                                  "Volume del Renderer, i suoi cursori, lo Script, Save e load =="));
    const QString kTorus = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Torus.json");
    const QString kSphere = QStringLiteral("surfaces/Parametric/Surfaces/Equations/R3/Sphere.json");
    QRadioButton *radio = m_mw->m_radioVolume;
    if (!radio || !m_mw->m_volumePanel) {
        check(false, QStringLiteral("il radio Volume o il suo pannello mancano"));
        return;
    }

    const auto newScene = [this]() {
        m_discardOnPrompt = true;
        m_mw->onNewSceneClicked();
        wait(300);
        m_discardOnPrompt = false;
    };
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

    // FUORI DA UNA SCENA 3D il radio non c'e'.
    newScene();
    check(!radio->isVisible() || !radio->isVisibleTo(ui->panelBackgroundTarget),
          QStringLiteral("dopo NEW, senza scena: il radio Volume non c'e'"));
    m_mw->startScene(Space::Space4D);
    wait(200);
    check(!radio->isVisibleTo(ui->panelBackgroundTarget), QStringLiteral("scena 4D: il radio Volume non c'e'"));
    newScene();
    m_mw->startScene(Space::Space3D);
    wait(300);
    check(radio->isVisibleTo(ui->panelBackgroundTarget), QStringLiteral("scena 3D: il radio Volume c'e'"));
    if (!buildSceneOn(false, kTorus)) return;
    wait(300);

    // IL CLIC SU VOLUME: il bersaglio, i cursori al posto della forma, la casella.
    const QImage off = shot(QStringLiteral("scene-volume-off.png"));
    const double msOff = frameMs(20);
    radio->click();
    wait(200);
    check(m_mw->editingVolume() && radio->isChecked() && !ui->radioBackground->isChecked()
              && !ui->radioSurface->isChecked(),
          QStringLiteral("clic su Volume: il bersaglio e' il volume, gli altri radio spenti"));
    check(m_mw->m_volumePanel->isVisibleTo(ui->panelBackgroundControls)
              && !ui->panelBgLock->isVisibleTo(ui->panelBackgroundControls),
          QStringLiteral("col Volume i suoi cursori al posto della forma dello sfondo"));
    check(ui->chkBoxTexture->text() == QLatin1String("Volume Texture") && ui->chkBoxTexture->isEnabled()
              && !ui->chkBoxTexture->isChecked(),
          QStringLiteral("la casella dice Volume Texture, accesa, senza spunta (%1)").arg(ui->chkBoxTexture->text()));
    check(!ui->panelSurfaceModes->isEnabled() && !ui->btnFlatPreview->isEnabled(),
          QStringLiteral("col Volume i modi della superficie e la vista 2D sono spenti"));

    // LA CASELLA: il volume di prova del motore, che si vede.
    ui->chkBoxTexture->click();
    const QImage on = shot(QStringLiteral("scene-volume-on.png"));
    check(m_mw->m_scene.volumeEnabled && gl->isVolumeEnabled() && gl->volumeShown() && gl->volumeError().isEmpty(),
          QStringLiteral("casella spuntata: il volume di prova si disegna, il codice compila (%1)").arg(gl->volumeError()));
    const int changed = differing(off, on);
    check(changed > 100, QStringLiteral("col volume l'immagine cambia (%1 punti su %2)")
                             .arg(changed).arg((off.width() / 4) * (off.height() / 4)));
    check(ui->radioTexColor1->isEnabled() && ui->radioTexColor2->isEnabled() && ui->sliderR->isEnabled(),
          QStringLiteral("il volume di prova usa i due colori: Color 1/2 e gli slider accesi"));
    const double msOn = frameMs(20);
    m_lines.append(QStringLiteral("   tempo per fotogramma (grab): senza volume %1 ms, col volume %2 ms, %3x%4 pixel, colonne di %5 px")
                       .arg(msOff, 0, 'f', 1).arg(msOn, 0, 'f', 1).arg(on.width()).arg(on.height())
                       .arg(gl->volumeTilePixels()));

    // IL COLORE: lo slider R su Color 1 cambia il colore del volume.
    ui->radioTexColor1->click();
    const QColor before = m_mw->m_scene.volumeCol1;
    ui->sliderR->setValue(before.red() > 128 ? 20 : 240);
    wait(100);
    check(m_mw->m_scene.volumeCol1.red() == ui->sliderR->value() && m_mw->m_scene.volumeCol1 != before,
          QStringLiteral("slider R con Color 1: cambia il colore 1 del volume (%1 -> %2)")
              .arg(before.name(), m_mw->m_scene.volumeCol1.name()));

    // I CURSORI: Density, Quality, Scale, Reach scrivono scena e motore.
    m_mw->m_volumeDensitySlider->setValue(m_mw->m_volumeDensitySlider->maximum());
    m_mw->m_volumeQualitySlider->setValue(GLWidget::kVolumeQualityMax);
    m_mw->m_volumeScaleSlider->setValue(50);
    m_mw->m_volumeReachSlider->setValue(m_mw->m_volumeReachSlider->maximum());
    wait(100);
    check(std::abs(gl->volumeDensity() - 10.0f) < 0.01f && std::abs(m_mw->m_scene.volumeDensity - 10.0f) < 0.01f,
          QStringLiteral("Density al massimo: 10 (%1)").arg(gl->volumeDensity()));
    check(gl->volumeTilePixels() == 2 && m_mw->m_scene.volumeQuality == GLWidget::kVolumeQualityMax,
          QStringLiteral("Quality al massimo: colonne di 2 pixel (%1)").arg(gl->volumeTilePixels()));
    check(std::abs(gl->volumeScale() - std::sqrt(0.1f)) < 0.01f,
          QStringLiteral("Scale a un quarto: 0.32 (%1)").arg(gl->volumeScale()));
    check(std::abs(gl->volumeReach() - 200.0f) < 0.01f, QStringLiteral("Reach al massimo: 200 (%1)").arg(gl->volumeReach()));
    shot(QStringLiteral("scene-volume-dense.png"));
    m_lines.append(QStringLiteral("   colonne di 2 px, Density 10: %1 ms").arg(frameMs(10), 0, 'f', 1));
    m_mw->m_volumeDensitySlider->setValue(100);
    m_mw->m_volumeQualitySlider->setValue(GLWidget::defaultVolumeQuality());
    m_mw->m_volumeScaleSlider->setValue(100);
    m_mw->m_volumeReachSlider->setValue(140);   // 2 * 100^0.7 = 50.2
    wait(100);

    // LO SCRIPT: un codice animato, eseguito col Run del dock.
    setScriptMode(MainWindow::ScriptModeTexture);
    const QString animated = QStringLiteral(
        "vec4 volume(vec3 p) {\n"
        "    float d = vol_fbm(p * 0.4 + vec3(0.0, 0.0, 0.3 * t), 4);\n"
        "    d = smoothstep(0.5, 0.8, d);\n"
        "    return vec4(u_col1 * d * 0.6 + u_col2 * 0.05, d * 0.3);\n"
        "}\n");
    m_mw->setScriptText(MainWindow::SlotVolumeTexture, animated);
    m_mw->updateScriptButtonText();
    check(ui->txtScriptEditor->toPlainText() == animated
              && ui->btnRunCurrentScript->text() == QLatin1String("Run Volume Texture"),
          QStringLiteral("dock Script col Volume: l'editor mostra il suo slot, il tasto dice Run Volume Texture (%1)")
              .arg(ui->btnRunCurrentScript->text()));
    ui->btnRunCurrentScript->click();
    wait(300);
    const float t0 = gl->volumeTime();
    wait(500);
    check(m_mw->m_scene.volumeCode == animated && gl->volumeCode() == animated && gl->isVolumeAnimating()
              && gl->volumeTime() > t0 && m_mw->m_scene.volumeLibName.isEmpty(),
          QStringLiteral("Run: il codice va nel volume, l'orologio gira (%1 -> %2 s)").arg(t0).arg(gl->volumeTime()));
    check(ui->btnRunCurrentScript->text() == QLatin1String("Stop Volume Texture"),
          QStringLiteral("orologio in moto: il tasto dice Stop Volume Texture (%1)").arg(ui->btnRunCurrentScript->text()));
    ui->btnRunCurrentScript->click();
    wait(200);
    const float t1 = gl->volumeTime();
    wait(400);
    check(!gl->isVolumeAnimating() && std::abs(gl->volumeTime() - t1) < 1e-6f && m_mw->m_userStoppedVolumeClock,
          QStringLiteral("Stop: l'orologio del volume si ferma (%1 s)").arg(gl->volumeTime()));
    ui->btnRunCurrentScript->click();
    wait(300);
    check(gl->isVolumeAnimating() && !m_mw->m_userStoppedVolumeClock,
          QStringLiteral("Run di nuovo: l'orologio riparte"));
    // Il master: STOP ferma anche il volume, START lo riaccende.
    if (m_mw->m_btnStart->text().toUpper() == QLatin1String("STOP")) m_mw->m_btnStart->click();
    else m_mw->performMasterStop();
    wait(100);
    check(!gl->isVolumeAnimating(), QStringLiteral("master STOP: il volume si ferma"));
    check(m_mw->m_btnStart->text().toUpper() == QLatin1String("START"),
          QStringLiteral("dopo lo STOP il master dice START (%1)").arg(m_mw->m_btnStart->text()));
    m_mw->m_btnStart->click();
    wait(200);
    check(gl->isVolumeAnimating(), QStringLiteral("master START: il volume riparte"));
    shot(QStringLiteral("scene-volume-script.png"));

    // UNA TEXTURE NON VOLUME col bersaglio Volume: rifiutata.
    {
        const LibraryItem *proc = nullptr;
        for (const LibraryItem &it : m_mw->m_libraryManager.m_textures)
            if (!it.isVolume && !it.isImage && !it.isImplicitMode) { proc = &it; break; }
        if (proc) {
            m_lastPopup.clear();
            const QString codeBefore = m_mw->m_scene.volumeCode;
            m_mw->handleTextureSelection(int(proc - m_mw->m_libraryManager.m_textures.data()));
            wait(300);
            check(m_lastPopup.contains(QLatin1String("Only volume textures")) && m_mw->m_scene.volumeCode == codeBefore,
                  QStringLiteral("texture procedurale col Volume: rifiutata, il volume resta (%1)").arg(m_lastPopup));
        }
    }

    // SAVE della scena e LOAD: il volume nel record dell'ambiente, e torna.
    PresetSerializer::MotionRunState run;
    const QJsonObject scene = m_mw->m_presetSerializer->buildSceneJson(QStringLiteral("Volume"), run, false);
    const QJsonObject vol = scene.value(QStringLiteral("environment")).toObject().value(QStringLiteral("volume")).toObject();
    check(vol.value(QStringLiteral("enabled")).toBool() && vol.value(QStringLiteral("code")).toString() == animated
              && std::abs(vol.value(QStringLiteral("reach")).toDouble() - m_mw->m_scene.volumeReach) < 1e-3
              && vol.value(QStringLiteral("col1")).toString() == m_mw->m_scene.volumeCol1.name(),
          QStringLiteral("Save della scena: il volume nel record dell'ambiente (acceso, codice, Reach, colore)"));
    const QString path = m_outDir + QStringLiteral("/scene-volume.json");
    {
        QFile f(path);
        check(f.open(QIODevice::WriteOnly) && f.write(QJsonDocument(scene).toJson()) > 0,
              QStringLiteral("scena scritta in %1").arg(path));
    }
    const float savedReach = m_mw->m_scene.volumeReach;
    const QColor savedCol1 = m_mw->m_scene.volumeCol1;
    if (!loadSurface(kSphere)) return;
    check(!m_mw->m_scene.volumeEnabled && !gl->isVolumeEnabled() && m_mw->m_scene.volumeCode.isEmpty(),
          QStringLiteral("dopo una superficie il volume e' spento e vuoto"));
    m_discardOnPrompt = true;
    const bool loaded = m_mw->loadSceneFile(path);
    m_discardOnPrompt = false;
    wait(400);
    check(loaded && m_mw->m_scene.volumeEnabled && gl->volumeShown() && gl->volumeCode() == animated
              && std::abs(gl->volumeReach() - savedReach) < 1e-3f && m_mw->m_scene.volumeCol1 == savedCol1
              && gl->isVolumeAnimating(),
          QStringLiteral("load della scena: il volume torna, acceso, animato, coi suoi cursori e colori"));
    check(!m_mw->hasUnsavedWork(), QStringLiteral("scena appena aperta: niente lavoro da salvare"));
    // La scena riaperta senza il volume, per confronto con le immagini col volume.
    gl->setVolumeEnabled(false);
    shot(QStringLiteral("scene-volume-reloaded-off.png"));
    gl->setVolumeEnabled(true);
    // Un cursore del volume: lavoro da salvare.
    m_mw->m_volumeDensitySlider->setValue(150);
    wait(100);
    check(m_mw->hasUnsavedWork(), QStringLiteral("Density cambiata: lavoro da salvare"));
    m_mw->m_volumeDensitySlider->setValue(100);
    wait(100);

    // Da un oggetto selezionato il bersaglio Volume resta disponibile.
    radio->click();
    wait(100);
    m_mw->selectSceneObject(1);
    wait(200);
    check(m_mw->editingVolume(), QStringLiteral("selezionando un oggetto il bersaglio Volume resta"));

    // CAMBIO DI SPAZIO: in H3 il radio sparisce e il dock torna sullo sfondo.
    m_mw->setSceneSpace(Space::SpaceH3);
    wait(300);
    check(!radio->isVisibleTo(ui->panelBackgroundTarget) && m_mw->editingBackground() && !gl->volumeShown(),
          QStringLiteral("scena H3: niente radio Volume, il dock e' sullo sfondo, il volume non si disegna"));
    m_mw->setSceneSpace(Space::Space3D);
    wait(300);
    check(radio->isVisibleTo(ui->panelBackgroundTarget) && gl->volumeShown(),
          QStringLiteral("di nuovo 3D: il radio torna e il volume si rivede"));

    // LE TEXTURE DELLA LIBRARY (Textures > Volumes): scelte col Volume, e
    // rifiutate da un altro bersaglio.
    {
        const auto volumeIndex = [this](const QString &name) {
            const QList<LibraryItem> &all = m_mw->m_libraryManager.m_textures;
            for (int i = 0; i < all.size(); ++i)
                if (all[i].isVolume && all[i].name == name) return i;
            return -1;
        };
        const int nebula = volumeIndex(QStringLiteral("Nebula"));
        const int corona = volumeIndex(QStringLiteral("Corona Glow and Stars"));
        check(nebula >= 0 && corona >= 0,
              QStringLiteral("in Library > Textures > Volumes: Nebula e Corona Glow and Stars"));
        if (nebula >= 0 && corona >= 0) {
            ui->radioBackground->click();
            wait(200);
            m_lastPopup.clear();
            const QString bgBefore = m_mw->m_scene.bgTextureCode;
            m_mw->handleTextureSelection(nebula);
            wait(300);
            check(m_lastPopup.contains(QLatin1String("Volume textures fill the space")) && m_mw->m_scene.bgTextureCode == bgBefore,
                  QStringLiteral("Nebula col bersaglio Background: rifiutata, lo sfondo resta (%1)").arg(m_lastPopup));
            radio->click();
            wait(200);
            for (int idx : { nebula, corona }) {
                const LibraryItem item = m_mw->m_libraryManager.getTexture(idx);
                m_mw->handleTextureSelection(idx);
                wait(600);
                const QString name = item.name;
                check(m_mw->m_scene.volumeEnabled && m_mw->m_scene.volumeLibName == name
                          && m_mw->m_scene.volumeCode == item.scriptCode && gl->volumeShown()
                          && gl->volumeError().isEmpty() && m_mw->m_scene.volumeCol1 == QColor(item.color1),
                      QStringLiteral("%1 col Volume: nel volume, coi suoi colori, compila (%2)").arg(name, gl->volumeError()));
                const QString file = QStringLiteral("scene-volume-%1").arg(name.toLower().replace(QLatin1Char(' '), QLatin1Char('-')));
                shot(file + QStringLiteral(".png"));
                m_lines.append(QStringLiteral("   %1: %2 ms per fotogramma").arg(name).arg(frameMs(10), 0, 'f', 1));
                // Dentro: la camera vola verso il centro della scena.
                gl->setCameraPos(QVector3D(0.0f, 0.0f, 1.2f));
                shot(file + QStringLiteral("-inside.png"));
                gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
            }
        }
    }

    // ORTOGONALE COL VOLUME (scelta dell'utente, 2026-12-05): si taglia al piano
    // della camera come in prospettiva, cosi' il gas vela tutto cio' che si
    // vede (prima gli spigoli del reticolo dietro la camera restavano righe
    // nette sopra le nubi). Il toro dietro la camera: senza volume si vede,
    // col volume no.
    {
        const auto greenPoints = [](const QImage &img) {
            int n = 0;
            for (int y = 0; y < img.height(); y += 4)
                for (int x = 0; x < img.width(); x += 4) {
                    const QColor c = img.pixelColor(x, y);
                    if (c.green() > c.red() + 40 && c.green() > c.blue() + 40) ++n;
                }
            return n;
        };
        gl->setSceneLattice(true);
        m_mw->refreshLatticeControls();
        gl->setProjectionMode(GLWidget::Ortho4D);
        m_mw->updateProjectionButtonText();
        wait(200);
        const int front = greenPoints(shot(QStringLiteral("scene-volume-ortho.png")));
        // La camera oltre il toro, che le resta alle spalle.
        gl->setCameraPos(QVector3D(0.0f, 0.0f, -3.0f));
        wait(200);
        const int behindOn = greenPoints(shot(QStringLiteral("scene-volume-ortho-behind.png")));
        gl->setVolumeEnabled(false);
        const int behindOff = greenPoints(shot(QStringLiteral("scene-volume-ortho-behind-off.png")));
        gl->setVolumeEnabled(true);
        check(front > 1000 && behindOff > 1000 && behindOn < 50,
              QStringLiteral("Orthogonal: il toro davanti si vede (%1), dietro la camera senza volume si vede (%2), "
                             "col volume no (%3)").arg(front).arg(behindOff).arg(behindOn));
        gl->setCameraPos(QVector3D(0.0f, 0.0f, 4.0f));
        gl->setProjectionMode(GLWidget::Perspective4D);
        m_mw->updateProjectionButtonText();
        gl->setSceneLattice(false);
        m_mw->refreshLatticeControls();
        wait(200);
    }

    // NEW: il volume se ne va.
    newScene();
    check(!m_mw->m_scene.volumeEnabled && !gl->isVolumeEnabled() && m_mw->m_scene.volumeCode.isEmpty()
              && !m_mw->editingVolume(),
          QStringLiteral("NEW: volume spento e vuoto, bersaglio non piu' Volume"));
}
