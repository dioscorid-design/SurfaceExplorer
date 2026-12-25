#include "libraryfileoperations.h"
#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "libraryfolders.h"

#include <QTreeWidget>
#include <QSettings>
#include <QFile>
#include <QDir>
#include <QMessageBox>
#include <QFileInfo>
#include <QCheckBox>
#include <QPushButton>
#include <QDebug>

LibraryFileOperations::LibraryFileOperations(MainWindow *parent)
    : QObject(parent), m_mainWindow(parent)
{
}

void LibraryFileOperations::performCut(QTreeWidgetItem* targetItem)
{
    QTreeWidget *targetTree = nullptr;
    QList<QTreeWidgetItem*> items;

    if (targetItem) {
        targetTree = targetItem->treeWidget();
        if (targetItem->isSelected()) items = targetTree->selectedItems();
        else items.append(targetItem);
    } else {
        QTreeWidgetItem* current = m_mainWindow->getCurrentLibraryItem();
        if (current) {
            targetTree = current->treeWidget();
            items = targetTree->selectedItems();
        }
    }

    if (items.isEmpty()) return;

    m_mainWindow->m_cutFilePaths.clear();
    m_mainWindow->m_cutTexturePaths.clear();
    m_mainWindow->m_isCopyOperation = false;

    for (QTreeWidgetItem *item : items) {
        bool success = false;
        if (item->data(0, Qt::UserRole).isValid()) {
            int index = item->data(0, Qt::UserRole).toInt();
            m_mainWindow->m_cutFilePaths.append(m_mainWindow->m_libraryManager.getSurface(index).filePath);
            success = true;
        }
        else if (item->data(0, Qt::UserRole + 2).isValid()) {
            int index = item->data(0, Qt::UserRole + 2).toInt();
            m_mainWindow->m_cutFilePaths.append(m_mainWindow->m_libraryManager.getMotion(index).filePath);
            success = true;
        }
        else if (item->data(0, Qt::UserRole + 1).isValid()) {
            int index = item->data(0, Qt::UserRole + 1).toInt();
            m_mainWindow->m_cutTexturePaths.append(m_mainWindow->m_libraryManager.getTexture(index).filePath);
            success = true;
        }
        else if (item->data(0, Qt::UserRole + 3).isValid()) {
            int index = item->data(0, Qt::UserRole + 3).toInt();
            m_mainWindow->m_cutFilePaths.append(m_mainWindow->m_libraryManager.getSound(index).filePath);
            success = true;
        }
        else if (item->data(0, Qt::UserRole + 10).isValid()) {
            m_mainWindow->m_cutFilePaths.append(item->data(0, Qt::UserRole + 10).toString());
            success = true;
        }

        if (success) {
            item->setForeground(0, QBrush(Qt::gray));
        }
    }
}

void LibraryFileOperations::performCopy(QTreeWidgetItem* targetItem)
{
    QTreeWidget *targetTree = nullptr;
    QList<QTreeWidgetItem*> items;

    if (targetItem) {
        targetTree = targetItem->treeWidget();
        if (targetItem->isSelected()) items = targetTree->selectedItems();
        else items.append(targetItem);
    } else {
        QTreeWidgetItem* current = m_mainWindow->getCurrentLibraryItem();
        if (current) {
            targetTree = current->treeWidget();
            items = targetTree->selectedItems();
        }
    }

    if (items.isEmpty()) return;

    m_mainWindow->m_cutFilePaths.clear();
    m_mainWindow->m_cutTexturePaths.clear();
    m_mainWindow->m_isCopyOperation = true;

    for (QTreeWidgetItem *item : items) {
        if (item->data(0, Qt::UserRole).isValid()) {
            m_mainWindow->m_cutFilePaths.append(m_mainWindow->m_libraryManager.getSurface(item->data(0, Qt::UserRole).toInt()).filePath);
        }
        else if (item->data(0, Qt::UserRole + 2).isValid()) {
            m_mainWindow->m_cutFilePaths.append(m_mainWindow->m_libraryManager.getMotion(item->data(0, Qt::UserRole + 2).toInt()).filePath);
        }
        else if (item->data(0, Qt::UserRole + 1).isValid()) {
            m_mainWindow->m_cutTexturePaths.append(m_mainWindow->m_libraryManager.getTexture(item->data(0, Qt::UserRole + 1).toInt()).filePath);
        }
        else if (item->data(0, Qt::UserRole + 3).isValid()) {
            m_mainWindow->m_cutFilePaths.append(m_mainWindow->m_libraryManager.getSound(item->data(0, Qt::UserRole + 3).toInt()).filePath);
        }
        else if (item->data(0, Qt::UserRole + 10).isValid()) {
            m_mainWindow->m_cutFilePaths.append(item->data(0, Qt::UserRole + 10).toString());
        }
    }

    m_mainWindow->m_cutFilePaths.removeDuplicates();
    m_mainWindow->m_cutTexturePaths.removeDuplicates();
}

LibraryFileOperations::CollisionChoice
LibraryFileOperations::resolveMoveCollision(const QString &fileName, QString &destPath,
                                            bool multiple, int &applyToAllChoice)
{
    // Riusa una scelta gia' presa per questo batch ("Applica a tutti").
    if (applyToAllChoice == static_cast<int>(CollisionChoice::Overwrite)) {
        return CollisionChoice::Overwrite;
    }
    if (applyToAllChoice == static_cast<int>(CollisionChoice::KeepBoth)) {
        // Trova un nome _copyN libero nella cartella di destinazione.
        QFileInfo fi(destPath);
        QString dir = fi.absolutePath();
        QString base = fi.completeBaseName();
        QString suffix = fi.suffix();
        if (!suffix.isEmpty()) suffix = "." + suffix;
        int copyIndex = 1;
        QString candidate;
        do {
            candidate = dir + "/" + base + QString("_copy%1").arg(copyIndex) + suffix;
            copyIndex++;
        } while (QFileInfo::exists(candidate));
        destPath = candidate;
        return CollisionChoice::KeepBoth;
    }

    QMessageBox box(m_mainWindow);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(tr("File already exists"));
    box.setText(tr("A file named \"%1\" already exists in the destination folder.").arg(fileName));
    box.setInformativeText(tr("What do you want to do?"));

    QPushButton *overwriteBtn = box.addButton(tr("Overwrite"), QMessageBox::AcceptRole);
    QPushButton *keepBothBtn  = box.addButton(tr("Keep both"), QMessageBox::ActionRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(keepBothBtn);

    QCheckBox *applyAll = nullptr;
    if (multiple) {
        applyAll = new QCheckBox(tr("Apply to all"), &box);
        box.setCheckBox(applyAll);
    }

    box.exec();

    CollisionChoice choice = CollisionChoice::Cancel;
    if (box.clickedButton() == overwriteBtn) {
        choice = CollisionChoice::Overwrite;
    } else if (box.clickedButton() == keepBothBtn) {
        choice = CollisionChoice::KeepBoth;
        QFileInfo fi(destPath);
        QString dir = fi.absolutePath();
        QString base = fi.completeBaseName();
        QString suffix = fi.suffix();
        if (!suffix.isEmpty()) suffix = "." + suffix;
        int copyIndex = 1;
        QString candidate;
        do {
            candidate = dir + "/" + base + QString("_copy%1").arg(copyIndex) + suffix;
            copyIndex++;
        } while (QFileInfo::exists(candidate));
        destPath = candidate;
    }

    // "Annulla" non viene mai applicato a tutti: ogni file resta annullabile
    // singolarmente, ma se scelto Overwrite/KeepBoth con la spunta lo ricordiamo.
    if (applyAll && applyAll->isChecked() && choice != CollisionChoice::Cancel) {
        applyToAllChoice = static_cast<int>(choice);
    }

    return choice;
}

QString LibraryFileOperations::pasteDestination()
{
    QTreeWidgetItem *currentItem = m_mainWindow->getCurrentLibraryItem();

    if (currentItem && currentItem->data(0, Qt::UserRole + 10).isValid()) {
        return currentItem->data(0, Qt::UserRole + 10).toString();
    }
    if (currentItem && currentItem->data(0, Qt::UserRole).isValid()) {
        return QFileInfo(m_mainWindow->m_libraryManager.getSurface(currentItem->data(0, Qt::UserRole).toInt()).filePath).absolutePath();
    }
    if (currentItem && currentItem->data(0, Qt::UserRole + 2).isValid()) {
        return QFileInfo(m_mainWindow->m_libraryManager.getMotion(currentItem->data(0, Qt::UserRole + 2).toInt()).filePath).absolutePath();
    }
    // Accanto al suono selezionato (mancava, e si finiva nella radice del ramo).
    if (currentItem && currentItem->data(0, Qt::UserRole + 3).isValid()) {
        return QFileInfo(m_mainWindow->m_libraryManager.getSound(currentItem->data(0, Qt::UserRole + 3).toInt()).filePath).absolutePath();
    }

    // Nessuna voce: la radice del ramo da cui viene il primo file, per
    // POSIZIONE (LibraryFolders::branchOf). Prima lo si indovinava cercando
    // "record", "motion", "sound" nel percorso: una Shape con una di quelle
    // parole nel nome o nelle cartelle finiva in un altro ramo.
    const LibraryFolders::Branch branch = LibraryFolders::branchOf(m_mainWindow->m_cutFilePaths.first());
    return LibraryFolders::branchDir(branch == LibraryFolders::Branch::None
                                     ? LibraryFolders::Branch::Surfaces : branch);
}

void LibraryFileOperations::performPasteExample(const QString &destDirOverride)
{
    static bool isPasting = false;
    if (isPasting) return;
    isPasting = true;

    if (m_mainWindow->m_cutFilePaths.isEmpty()) {
        isPasting = false;
        return;
    }

    // Destinazione esplicita (ramo principale): il menu ci passa gia' la root della
    // categoria, quindi saltiamo del tutto la deduzione da item selezionato/euristica.
    const QString destDir = destDirOverride.isEmpty() ? pasteDestination() : destDirOverride;

    // Su iOS/Android la sottocartella di destinazione puo' non esistere ancora nel
    // container (prima scrittura): senza questo mkpath sia QFile::rename che
    // QFile::copy falliscono in silenzio -> opCount 0 -> nessun refresh -> il paste
    // "non fa nulla". Stessa garanzia gia' applicata in saveMotion/saveSurface.
    if (!destDir.isEmpty() && !QDir(destDir).exists())
        QDir().mkpath(destDir);

    int opCount = 0;
    int failed = 0;
    const bool copying = m_mainWindow->m_isCopyOperation;
    int applyToAllChoice = -1;
    const bool multiple = m_mainWindow->m_cutFilePaths.size() > 1;
    QStringList pastedPaths;
    for (const QString &sourcePath : m_mainWindow->m_cutFilePaths) {
        QFileInfo fi(sourcePath);
        // Prima dello spostamento: dopo la sorgente non esiste piu'.
        const bool sourceIsDir = fi.isDir();
        QString newFilePath = destDir + "/" + fi.fileName();

        if (!m_mainWindow->m_isCopyOperation && QFileInfo(sourcePath).canonicalFilePath() == QFileInfo(newFilePath).canonicalFilePath()) {
            continue;
        }

        // Una cartella non si incolla dentro se stessa ne' in una sua
        // sottocartella (la copia non finirebbe mai). Si guarda la cartella di
        // DESTINAZIONE: incollarla accanto a se stessa e' una copia legittima
        // ("Paths" -> "Paths_copy1"), che il vecchio controllo sul percorso
        // finale scartava -- come scartava "Paths" incollata in "Paths2".
        if (fi.isDir() && isSameOrInside(destDir, sourcePath)) continue;

        if (QFileInfo(newFilePath).exists() && m_mainWindow->m_isCopyOperation) {
            QString baseName = fi.completeBaseName();
            QString suffix = fi.suffix();
            if(!suffix.isEmpty()) suffix = "." + suffix;

            int copyIndex = 1;
            while (QFileInfo(newFilePath).exists()) {
                newFilePath = destDir + "/" + baseName + QString("_copy%1").arg(copyIndex) + suffix;
                copyIndex++;
            }
        }

        // Move di un file su un omonimo: chiedi all'utente (prima era azione nulla,
        // perche' QFile::rename/copy falliscono in silenzio sulla destinazione esistente).
        if (!m_mainWindow->m_isCopyOperation && !fi.isDir() && QFileInfo::exists(newFilePath)) {
            CollisionChoice choice = resolveMoveCollision(fi.fileName(), newFilePath, multiple, applyToAllChoice);
            if (choice == CollisionChoice::Cancel) continue;
            if (choice == CollisionChoice::Overwrite) {
                if (!backupBeforeOverwrite(newFilePath)) { failed++; continue; } // salvabile via undo
                QFile::remove(newFilePath);
            }
            // KeepBoth: newFilePath e' gia' stato riscritto col suffisso _copyN.
        }

        const bool ok = m_mainWindow->m_isCopyOperation ? copyPath(sourcePath, newFilePath)
                                                   : movePath(sourcePath, newFilePath);
        if (!ok) failed++;
        if (ok) {
            opCount++;
            pastedPaths << newFilePath;
            // Spostamento: i percorsi ricordati seguono la voce.
            if (!m_mainWindow->m_isCopyOperation)
                m_mainWindow->remapLibraryPaths(sourcePath, newFilePath, sourceIsDir);
        }
    }

    if (opCount > 0) {
        if (!m_mainWindow->m_isCopyOperation) m_mainWindow->m_cutFilePaths.clear();
        m_mainWindow->refreshAndFocusPaths(pastedPaths);
    } else {
        // opCount 0 con lista non vuota = copy/rename falliti (permessi, cartella
        // sparita) oppure destinazione = origine. Prima era silenzio totale ("il
        // paste non fa niente"): su mobile diamo un riscontro esplicito.
        if (failed == 0) notifyPasteNoOp(destDir);
    }
    warnNotTransferred(failed, copying, destDir);
    isPasting = false;
}

void LibraryFileOperations::performPasteTexture(const QString &destDirOverride)
{
    if (m_mainWindow->m_cutTexturePaths.isEmpty()) return;

    QSettings settings;

    // Destinazione esplicita dal ramo principale (vedi performPasteExample).
    QString destDir = destDirOverride;

    if (destDir.isEmpty()) {
        QTreeWidgetItem *currentItem = m_mainWindow->getCurrentLibraryItem();

        if (currentItem && currentItem->data(0, Qt::UserRole + 10).isValid()) {
            destDir = currentItem->data(0, Qt::UserRole + 10).toString();
        }
        else if (currentItem && currentItem->data(0, Qt::UserRole + 1).isValid()) {
            destDir = QFileInfo(m_mainWindow->m_libraryManager.getTexture(currentItem->data(0, Qt::UserRole + 1).toInt()).filePath).absolutePath();
        }
        else {
            QString rootPath = settings.value("libraryRootPath").toString();
            // Case MINUSCOLO: cartella reale "/textures" (mainwindow ~7431).
            destDir = settings.value("pathTextures", rootPath + "/textures").toString();
        }
    }

    if (destDir.isEmpty()) return;

    // Vedi performPasteExample: garantiamo l'esistenza della cartella di
    // destinazione, altrimenti su mobile copy/rename falliscono in silenzio.
    if (!QDir(destDir).exists())
        QDir().mkpath(destDir);

    int opCount = 0;
    int failed = 0;
    const bool copying = m_mainWindow->m_isCopyOperation;
    int applyToAllChoice = -1;
    const bool multiple = m_mainWindow->m_cutTexturePaths.size() > 1;
    QStringList pastedPaths;
    for (const QString &sourcePath : m_mainWindow->m_cutTexturePaths) {
        QFileInfo fi(sourcePath);
        // Prima dello spostamento: dopo la sorgente non esiste piu'.
        const bool sourceIsDir = fi.isDir();
        QString newFilePath = destDir + "/" + fi.fileName();

        if (!m_mainWindow->m_isCopyOperation && QFileInfo(sourcePath).canonicalFilePath() == QFileInfo(newFilePath).canonicalFilePath()) {
            continue;
        }

        if (QFileInfo(newFilePath).exists()) {
            if (m_mainWindow->m_isCopyOperation) {
                // Copia: come prima, rinomina automaticamente _copyN.
                QString baseName = fi.completeBaseName();
                QString suffix = fi.suffix();
                if(!suffix.isEmpty()) suffix = "." + suffix;
                int copyIndex = 1;
                while (QFileInfo(newFilePath).exists()) {
                    newFilePath = destDir + "/" + baseName + QString("_copy%1").arg(copyIndex) + suffix;
                    copyIndex++;
                }
            } else {
                // Move su omonimo: chiedi all'utente.
                CollisionChoice choice = resolveMoveCollision(fi.fileName(), newFilePath, multiple, applyToAllChoice);
                if (choice == CollisionChoice::Cancel) continue;
                if (choice == CollisionChoice::Overwrite) {
                    if (!backupBeforeOverwrite(newFilePath)) { failed++; continue; }
                    QFile::remove(newFilePath);
                }
                // KeepBoth: newFilePath gia' riscritto col suffisso _copyN.
            }
        }

        const bool ok = m_mainWindow->m_isCopyOperation ? copyPath(sourcePath, newFilePath)
                                                   : movePath(sourcePath, newFilePath);
        if (!ok) failed++;
        if (ok) {
            opCount++;
            pastedPaths << newFilePath;
            // Spostamento: i percorsi ricordati seguono la voce.
            if (!m_mainWindow->m_isCopyOperation)
                m_mainWindow->remapLibraryPaths(sourcePath, newFilePath, sourceIsDir);
        }
    }

    if (opCount > 0) {
        if (!m_mainWindow->m_isCopyOperation) m_mainWindow->m_cutTexturePaths.clear();
        m_mainWindow->refreshAndFocusPaths(pastedPaths);
    } else {
        if (failed == 0) notifyPasteNoOp(destDir);
    }
    warnNotTransferred(failed, copying, destDir);
}

void LibraryFileOperations::deleteSelected()
{
    QTreeWidget *targetTree = nullptr;
    QTreeWidgetItem* currentItem = m_mainWindow->getCurrentLibraryItem();

    if (currentItem) {
        targetTree = currentItem->treeWidget();
    } else {
        if (!m_mainWindow->ui->treeSurfaces->selectedItems().isEmpty()) targetTree = m_mainWindow->ui->treeSurfaces;
        else if (!m_mainWindow->ui->treeTextures->selectedItems().isEmpty()) targetTree = m_mainWindow->ui->treeTextures;
        else if (!m_mainWindow->ui->treeMotions->selectedItems().isEmpty()) targetTree = m_mainWindow->ui->treeMotions;
        else if (!m_mainWindow->ui->treeSounds->selectedItems().isEmpty()) targetTree = m_mainWindow->ui->treeSounds;
    }

    if (!targetTree) return;

    QList<QTreeWidgetItem*> items = targetTree->selectedItems();
    if (items.isEmpty()) return;

    struct ItemToDelete { int index; LibraryType type; };
    QList<ItemToDelete> filesToDelete;
    QList<QString> physicalFoldersToDelete;
    QList<QString> reposToUnmount;

    QSettings settings;

    for (QTreeWidgetItem *item : items) {
        if (item->data(0, Qt::UserRole).isValid()) filesToDelete.append({item->data(0, Qt::UserRole).toInt(), LibraryType::Surface});
        else if (item->data(0, Qt::UserRole + 1).isValid()) filesToDelete.append({item->data(0, Qt::UserRole + 1).toInt(), LibraryType::Texture});
        else if (item->data(0, Qt::UserRole + 2).isValid()) filesToDelete.append({item->data(0, Qt::UserRole + 2).toInt(), LibraryType::Motion});
        else if (item->data(0, Qt::UserRole + 3).isValid()) filesToDelete.append({item->data(0, Qt::UserRole + 3).toInt(), LibraryType::Sound});
        else if (item->data(0, Qt::UserRole + 10).isValid()) {
            physicalFoldersToDelete.append(QDir::cleanPath(item->data(0, Qt::UserRole + 10).toString()));
        }
    }

    bool needRefresh = false;
    // Cio' che non e' andato nel cestino: lo si dice (prima il Delete non
    // faceva nulla, in silenzio).
    QStringList failed;

    if (!reposToUnmount.isEmpty()) {
        QString msg = QString("Do you want to remove %1 folder(s) from the library?\nFiles will NOT be deleted from the disk.").arg(reposToUnmount.count());
        if (QMessageBox::question(m_mainWindow, "Remove Repository", msg, QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes) {
            auto removePathFromSettings = [&](const QString &key) {
                QStringList list = settings.value(key).toStringList();
                bool changed = false;
                for (const QString &rem : reposToUnmount) {
                    if (list.removeOne(rem) || list.removeOne(QDir::cleanPath(rem))) changed = true;
                }
                if (changed) settings.setValue(key, list);
            };
            removePathFromSettings("repoPathsSurfaces"); removePathFromSettings("repoPathsTextures");
            removePathFromSettings("repoPathsMotions"); removePathFromSettings("repoPathsSounds");
            removePathFromSettings("repositoryPaths");
            needRefresh = true;
        }
    }

    if (!physicalFoldersToDelete.isEmpty()) {
        QString msg = QString("You are about to move %1 folder(s) to the Trash/Recycle Bin.\n\nAre you sure you want to proceed?").arg(physicalFoldersToDelete.count());
        if (QMessageBox::question(m_mainWindow, "Move Folders to Trash", msg, QMessageBox::Yes | QMessageBox::No) == QMessageBox::Yes) {
            for (const QString &path : physicalFoldersToDelete) {
                if (LibraryManager::moveToTrash(path, true)) needRefresh = true;
                else failed << QFileInfo(path).fileName();
            }
        }
    }

    std::sort(filesToDelete.begin(), filesToDelete.end(), [](const ItemToDelete &a, const ItemToDelete &b) { return a.index > b.index; });

    if (!filesToDelete.isEmpty()) m_mainWindow->m_undoStack.clear();

    int deletedCount = 0;
    for (const auto &it : filesToDelete) {
        DeletionBackup result = m_mainWindow->m_libraryManager.softDelete(it.index, it.type);
        if (result.isValid) {
            m_mainWindow->m_undoStack.append(result);
            deletedCount++;
        } else if (!result.originalPath.isEmpty()) {
            // Provato e non riuscito (le voci delle risorse, ":", non si provano).
            failed << QFileInfo(result.originalPath).fileName();
        }
    }

    if (deletedCount > 0 || needRefresh) {
        m_mainWindow->refreshRepositories();
        m_mainWindow->ui->actionUndoDelete->setEnabled(!m_mainWindow->m_undoStack.isEmpty());
    }
    if (!failed.isEmpty())
        QMessageBox::warning(m_mainWindow, QStringLiteral("Delete"),
                             QStringLiteral("Could not move to the Trash: %1.\n\nThe folder may be read-only, "
                                            "or on a disk that does not allow it.").arg(failed.join(QStringLiteral(", "))));
}

void LibraryFileOperations::undoDelete()
{
    if (m_mainWindow->m_undoStack.isEmpty()) return;

    bool restoredAny = false;
    for (const DeletionBackup &backup : m_mainWindow->m_undoStack) {
        if (m_mainWindow->m_libraryManager.restore(backup)) restoredAny = true;
    }

    if (restoredAny) {
        m_mainWindow->m_undoStack.clear();
        m_mainWindow->ui->actionUndoDelete->setEnabled(false);
        m_mainWindow->refreshRepositories();
    }
}

bool LibraryFileOperations::isSameOrInside(const QString &path, const QString &dir)
{
    const QString p = QDir::cleanPath(path);
    const QString d = QDir::cleanPath(dir);
    return p == d || p.startsWith(d + QLatin1Char('/'));
}

namespace {

// Un file, scritto direttamente al suo posto. Non QFile::copy: su una cartella
// condivisa dal Mac, aperta da Windows, scrive un file provvisorio e non riesce a
// dargli il nome (vedi installFactoryFile in libraryfolders.cpp).
bool copyOneFile(const QString &src, const QString &dst)
{
    if (QFileInfo::exists(dst)) return false;
    QFile in(src);
    if (!in.open(QIODevice::ReadOnly)) return false;
    QFile out(dst);
    if (!out.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return false;

    bool ok = true;
    while (ok && !in.atEnd()) {
        const QByteArray block = in.read(1 << 20);
        if (block.isEmpty()) break;
        ok = out.write(block) == block.size();
    }
    ok = ok && in.error() == QFileDevice::NoError && out.flush() && out.size() == in.size();
    out.close();
    ok = ok && out.error() == QFileDevice::NoError;
    if (!ok) {
        QFile::remove(dst);
        return false;
    }
    QFile::setPermissions(dst, QFile::ReadOwner | QFile::WriteOwner | QFile::ReadGroup);
    return true;
}

// Una cartella intera, file nascosti compresi: chi sposta cancella poi l'originale.
bool copyTree(const QString &src, const QString &dst)
{
    if (!QDir().mkpath(dst)) return false;
    const QDir dir(src);
    if (!dir.isReadable()) return false;
    const QFileInfoList entries =
        dir.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const QFileInfo &e : entries) {
        const QString target = dst + QLatin1Char('/') + e.fileName();
        if (!(e.isDir() ? copyTree(e.filePath(), target) : copyOneFile(e.filePath(), target)))
            return false;
    }
    return true;
}

} // namespace

bool LibraryFileOperations::copyPath(const QString &src, const QString &dst)
{
    const QFileInfo fi(src);
    if (!fi.exists() || QFileInfo::exists(dst)) return false;
    if (!fi.isDir()) return copyOneFile(src, dst);
    if (isSameOrInside(dst, src)) return false;   // dentro se stessa: non finirebbe mai

    if (copyTree(src, dst)) return true;
    QDir(dst).removeRecursively();   // non esisteva: c'e' solo la copia a meta'
    return false;
}

bool LibraryFileOperations::movePath(const QString &src, const QString &dst)
{
    const QFileInfo fi(src);
    if (!fi.exists() || QFileInfo::exists(dst)) return false;
    const bool isDir = fi.isDir();
    if (!(isDir ? QDir().rename(src, dst) : QFile::rename(src, dst))) {
        if (!copyPath(src, dst)) return false;
        if (isDir) QDir(src).removeRecursively();
        else QFile::remove(src);
    }
    LibraryFolders::markRemoved(src);
    LibraryFolders::clearRemoved(dst);
    return true;
}

void LibraryFileOperations::warnNotTransferred(int failed, bool copy, const QString &destDir)
{
    if (failed <= 0) return;
    QMessageBox::warning(m_mainWindow, copy ? "Not Everything Was Copied" : "Not Everything Was Moved",
                         QString("%1 item(s) could not be %2 to\n%3\n\n"
                                 "The originals are still in their place. An item with the same name "
                                 "may already be there, or the folder cannot be written.")
                             .arg(failed).arg(copy ? "copied" : "moved", destDir));
}

bool LibraryFileOperations::backupBeforeOverwrite(const QString &filePath)
{
    // Se il file non esiste, è un nuovo salvataggio, nessun rischio!
    if (!QFile::exists(filePath)) return true;

    const QString trashDir = LibraryFolders::root() + "/.trash";
    QDir().mkpath(trashDir);

    QString fileName = QFileInfo(filePath).fileName();
    // Aggiungiamo il tag "_backup_" per distinguerlo nel cestino
    QString trashPath = trashDir + "/" + QString::number(QDateTime::currentMSecsSinceEpoch()) + "_backup_" + fileName;

    // COPIAMO il file nel cestino PRIMA che venga sovrascritto
    if (!copyPath(filePath, trashPath)) return false;

    DeletionBackup backup;
    backup.backupPath = trashPath;      // <--- CORRETTO QUI (era trashPath)
    backup.originalPath = filePath;
    backup.isValid = true;

    // (Opzionale) Se la tua struct richiede di specificare un tipo per evitare crash, decommenta:
    // backup.data.type = LibraryType::Surface;

    // Inseriamo l'operazione nello stack
    m_mainWindow->m_undoStack.append(backup);

    // Adattiamo dinamicamente il testo del menu!
    m_mainWindow->ui->actionUndoDelete->setText("Undo Overwrite");
    m_mainWindow->ui->actionUndoDelete->setEnabled(true);
    return true;
}

void LibraryFileOperations::notifyPasteNoOp(const QString &destDir)
{
#if defined(Q_OS_IOS) || defined(Q_OS_ANDROID)
    QMessageBox::information(
        m_mainWindow, "Paste",
        QString("Nothing was pasted.\n\nThe items may already be in this folder, "
                "or the destination could not be written:\n%1")
            .arg(destDir));
#else
    Q_UNUSED(destDir);
#endif
}
