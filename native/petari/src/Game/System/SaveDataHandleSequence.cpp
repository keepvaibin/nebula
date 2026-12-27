#include "Game/System/SaveDataHandleSequence.hpp"
#include "Game/System/LumaSave.hpp"
#include <nebula_format.h>
#include <nebula_module.h>
#include "Game/LiveActor/Nerve.hpp"
#include "Game/Screen/SaveIcon.hpp"
#include "Game/Screen/SysInfoWindow.hpp"
#include "Game/System/SaveErrorSequence.hpp"
#include "Game/System/SaveRequest.hpp"
#include "Game/System/SaveDataHandler.hpp"
#include "Game/System/NebulaPresetSave.hpp"
#include "Game/System/UserFile.hpp"
#include "Game/Util/LayoutUtil.hpp"
#include "Game/Util/NerveUtil.hpp"
#include "Game/Util/SoundUtil.hpp"
#include "Game/Util/StarPointerUtil.hpp"
#include "Game/Util/StringUtil.hpp"
#include "Game/System/NebulaArena.hpp"
#include "Game/System/NebulaCalendar.hpp"
#include "Game/System/NebulaText.hpp"

namespace {
    NEW_NERVE(SaveDataHandleSequenceNoOperation, SaveDataHandleSequence, NoOperation);
    NEW_NERVE(SaveDataHandleSequenceSaveConfirm, SaveDataHandleSequence, SaveConfirm);
    NEW_NERVE(SaveDataHandleSequenceSave, SaveDataHandleSequence, Save);
    NEW_NERVE(SaveDataHandleSequenceSaveWindowDisappear, SaveDataHandleSequence, SaveWindowDisappear);
    NEW_NERVE(SaveDataHandleSequenceSaveDoneKeyWait, SaveDataHandleSequence, SaveDoneKeyWait);
    NEW_NERVE(SaveDataHandleSequenceSaveAllWithoutKeyWait, SaveDataHandleSequence, SaveAllWithoutKeyWait);
    NEW_NERVE(SaveDataHandleSequenceSaveAllWithoutKeyWaitDisappear, SaveDataHandleSequence, SaveAllWithoutKeyWaitDisappear);
    NEW_NERVE(SaveDataHandleSequenceSaveAllWithoutWindow, SaveDataHandleSequence, SaveAllWithoutWindow);
    NEW_NERVE(SaveDataHandleSequenceQuietSave, SaveDataHandleSequence, QuietSave);
    NEW_NERVE(SaveDataHandleSequencePreLoad, SaveDataHandleSequence, PreLoad);
    NEW_NERVE(SaveDataHandleSequencePreLoadDone, SaveDataHandleSequence, PreLoadDone);
    NEW_NERVE(SaveDataHandleSequenceNoSaveConfirmRemind, SaveDataHandleSequence, NoSaveConfirmRemind);
    NEW_NERVE(SaveDataHandleSequenceErrorHandling, SaveDataHandleSequence, ErrorHandling);
    NEW_NERVE(SaveDataHandleSequencePreLoadStuck, SaveDataHandleSequence, PreLoadStuck);
    NEW_NERVE(SaveDataHandleSequencePreLoadRestored, SaveDataHandleSequence, PreLoadRestored);

    // The windows' own text: the restored notice with its time, the stuck read's question.
    char16_t sNoticeText[512];

    // A scratch file each user file's config is read into for its time (the restored notice).
    UserFile* sTimeScratch = nullptr;

    // Appends `pText` (ASCII) to sNoticeText at *pLength.
    void appendAscii(s32* pLength, const char* pText) {
        const s32 capacity = static_cast< s32 >(sizeof(sNoticeText) / sizeof(sNoticeText[0]));
        while (*pText != '\0' && *pLength < capacity - 1) {
            sNoticeText[(*pLength)++] = static_cast< char16_t >(*pText++);
        }
        sNoticeText[*pLength] = u'\0';
    }
};  // namespace

SaveDataHandleSequence::SaveDataHandleSequence()
    : NerveExecutor("セーブ/ロード"), mCurrentUserFile(), mBackupUserFile(), mSaveDataHandler(), mSaveErrorSequence(),
      mSysInfoWindowConfirm(), mSysInfoWindowSave(), mSucceeded(), mIsConfirmRemind(), mIsSaveAndQuitMsg(), mIsCorrupted(), mIsNoSaveMode(), mWorkUserFile(),
      mNerveForError(), mSaveIcon(), mWindowFollows(false) {
    initNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
}

void SaveDataHandleSequence::initAfterResourceLoaded() {
    mCurrentUserFile = new UserFile();
    mBackupUserFile = new UserFile();
    mSaveDataHandler = new SaveDataHandler(mCurrentUserFile);

    mSysInfoWindowConfirm = MR::createSysInfoWindowExecuteWithChildren();
    mSysInfoWindowConfirm->kill();

    mSysInfoWindowSave = MR::createSysInfoWindowMiniExecuteWithChildren();
    mSysInfoWindowSave->kill();

    mSaveErrorSequence = new SaveErrorSequence(this, mSysInfoWindowConfirm);

    mSaveIcon = new SaveIcon(mSysInfoWindowSave);
    mSaveIcon->kill();
}

void SaveDataHandleSequence::update() {
    updateNerve();

    if (mSysInfoWindowConfirm != nullptr) {
        mSysInfoWindowConfirm->movement();
        mSysInfoWindowConfirm->calcAnim();
    }

    if (mSysInfoWindowSave != nullptr) {
        mSysInfoWindowSave->movement();
        mSysInfoWindowSave->calcAnim();
        mSaveIcon->movement();
        mSaveIcon->calcAnim();
    }

    if (isEnablePointer()) {
        MR::requestStarPointerModeSaveLoad(this);
    }
}

void SaveDataHandleSequence::draw() const {
    if (mSysInfoWindowConfirm != nullptr) {
        mSysInfoWindowConfirm->draw();
    }

    if (mSysInfoWindowSave != nullptr) {
        mSysInfoWindowSave->draw();
        mSaveIcon->draw();
    }
}

void SaveDataHandleSequence::startPreLoad() {
    setNerve(GET_NERVE_ANON(SaveDataHandleSequencePreLoad));
}

void SaveDataHandleSequence::startReload() {
    mCurrentUserFile->resetAllData();
    mCurrentUserFile->mIsPlayerMario = true;
    mSaveDataHandler->initializeAllUserFileMemory(mCurrentUserFile);
    mSaveCopyLoading = 0;
    mSaveDamaged = false;
    mSaveIsNewer = false;
    mSaveUnread = false;
    mPreLoadResume = false;
    mPreLoadState = 0;
    startPreLoad();
}

void SaveDataHandleSequence::startCreateUserFile(int index) {
    restoreUserFile(mCurrentUserFile, index, true);
    mCurrentUserFile->resetAllData();
    mCurrentUserFile->setCreated();
    mCurrentUserFile->updateLastModified();
    mSaveDataHandler->initializeUserFileMemory(index, mCurrentUserFile);
    luma::save::fileLoaded();  // the new file is the one in play, as a picked one is (services/save.md 1)
    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceSaveAllWithoutKeyWait));
}

void SaveDataHandleSequence::startDeleteUserFile(int index) {
    restoreUserFile(mCurrentUserFile, index, true);
    mCurrentUserFile->resetAllData();
    mSaveDataHandler->initializeUserFileMemory(index, mCurrentUserFile);
    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceSaveAllWithoutKeyWait));
}

void SaveDataHandleSequence::startSave(bool isConfirmRemind, bool isSaveAndQuitMsg) {
    mIsConfirmRemind = isConfirmRemind;
    mIsSaveAndQuitMsg = isSaveAndQuitMsg;
    mWindowFollows = false;
    mWorkUserFile = mCurrentUserFile;

    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceSaveConfirm));
}

void SaveDataHandleSequence::startSaveBackup(bool isConfirmRemind, bool isSaveAndQuitMsg) {
    mIsConfirmRemind = isConfirmRemind;
    mIsSaveAndQuitMsg = isSaveAndQuitMsg;
    mWindowFollows = false;
    mWorkUserFile = mBackupUserFile;

    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceSaveConfirm));
}

void SaveDataHandleSequence::startSaveAll() {
    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceSaveAllWithoutKeyWait));
}

bool SaveDataHandleSequence::startQuietSave() {
    if (isActive() || mPreLoadState != 1 || mIsNoSaveMode || mIsCorrupted || mSaveIsNewer || mSaveUnread) {
        return false;
    }
    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceQuietSave));
    return true;
}

// mSucceeded is the game's own sequences' answer: left as it was. A refused write is logged; the game's next save
// writes the same files (the forgotten ids are applied at every save) and shows its own error window if it fails too.
// A sequence the game starts meanwhile takes over; its request is queued behind this one (SaveDataHandler::isDone).
void SaveDataHandleSequence::exeQuietSave() {
    if (mSaveUnread) {
        setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
        return;
    }
    if (MR::isFirstStep(this)) {
        tellPowerStarsOfSave();
        mSaveDataHandler->requestSaveSaveData();
    }
    if (!mSaveDataHandler->isDone()) {
        return;
    }
    if (mSaveDataHandler->getLastResult() != SaveRequest::Result_Done) {
        nebula_log("save: the quiet save (a mod's values forgotten, or an older save converted) was refused (%d); the next "
                   "save writes the files out\n",
                   static_cast< int >(mSaveDataHandler->getLastResult()));
    }
    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
}

void SaveDataHandleSequence::startLoad(int userFileIndex, bool isPlayerMario) {
    restoreUserFile(mCurrentUserFile, userFileIndex, isPlayerMario);
    luma::save::fileLoaded();

    mSucceeded = true;

    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
}

void SaveDataHandleSequence::storeMiiOrIconId(int userFileIndex, const void* pMiiId, const u32* pIconId) {
    restoreUserFile(mCurrentUserFile, userFileIndex);
    mCurrentUserFile->setMiiOrIconId(pMiiId, pIconId);
    mCurrentUserFile->updateLastModified();
    mSaveDataHandler->storeUserFile(mCurrentUserFile);
}

void SaveDataHandleSequence::storeCopyUserFile(int indexDst, int indexSrc) {
    mSaveDataHandler->copyUserFileMemory(indexDst, indexSrc);
}

bool SaveDataHandleSequence::tryUnrecoverableError(SaveRequest::Result result) {
    if (mSaveErrorSequence->tryUnrecoverable(result)) {
        mNerveForError = GET_NERVE_ANON(SaveDataHandleSequenceNoOperation);

        setNerve(GET_NERVE_ANON(SaveDataHandleSequenceErrorHandling));

        return true;
    }

    return false;
}

bool SaveDataHandleSequence::isActive() const {
    return !isNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
}

bool SaveDataHandleSequence::isPreparedReset() const {
    // A read the drive never answered, which the player chose to play on without, is not waited for (its buffer stays the handler's).
    return mSaveDataHandler == nullptr || mSaveUnread || mSaveDataHandler->isDone();
}

void SaveDataHandleSequence::restoreFromReset() {
    mSaveErrorSequence->restoreFromReset();

    if (!MR::isDead(mSysInfoWindowConfirm)) {
        mSysInfoWindowConfirm->forceKill();
    }

    if (!MR::isDead(mSysInfoWindowSave)) {
        mSysInfoWindowSave->forceKill();
    }

    mSaveIcon->kill();
    mSucceeded = false;

    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
}

bool SaveDataHandleSequence::isInitializedGameDataHolder() const {
    return mCurrentUserFile != nullptr;
}

void SaveDataHandleSequence::restoreUserFile(UserFile* pUserFile, int index) {
    restoreUserFileConfigData(pUserFile, index);
    restoreUserFileGameData(pUserFile, index, pUserFile->isLastLoadedMario());
}

void SaveDataHandleSequence::restoreUserFile(UserFile* pUserFile, int index, bool isPlayerMario) {
    restoreUserFileConfigData(pUserFile, index);
    restoreUserFileGameData(pUserFile, index, isPlayerMario);
    pUserFile->setLastLoadedMario(isPlayerMario);
}

void SaveDataHandleSequence::backupCurrentUserFile() {
    mSaveDataHandler->copyUserFile(mBackupUserFile, mCurrentUserFile);
}

void SaveDataHandleSequence::exeNoOperation() {
    mIsConfirmRemind = false;
    mIsSaveAndQuitMsg = false;
    mIsNoSaveMode = false;
}

void SaveDataHandleSequence::exeSaveConfirm() {
    if (mIsNoSaveMode) {
        mWorkUserFile->setCreated();
        mWorkUserFile->updateLastModified();
        setNerve(GET_NERVE_ANON(SaveDataHandleSequenceSave));
    } else {
        bool isSelectedYes = false;
        const char* const pSystemMessageId = mIsSaveAndQuitMsg ? "System_Save07" : "System_Save00";

        if (!tryConfirm(pSystemMessageId, &isSelectedYes)) {
            // Yes opens Saving...; No, the reminder when there is one.
            if (MR::isFirstStep(this)) {
                mSysInfoWindowConfirm->setDimHandOver((mIsCorrupted ? SysInfoWindow::DimHandOver_None : SysInfoWindow::DimHandOver_Yes) |
                                                      (mIsConfirmRemind ? SysInfoWindow::DimHandOver_No : SysInfoWindow::DimHandOver_None));
            }
            return;
        }

        if (isSelectedYes) {
            mWorkUserFile->setCreated();
            mWorkUserFile->updateLastModified();
            setNerve(GET_NERVE_ANON(SaveDataHandleSequenceSave));
        } else if (mIsConfirmRemind) {
            setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoSaveConfirmRemind));
        } else {
            setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));

            mSucceeded = false;
        }
    }
}

void SaveDataHandleSequence::exeSave() {
    if (mSaveIsNewer) {
        // The file on the drive is a newer Nebula's: said again, and nothing is written.
        mSucceeded = true;
        mNerveForError = GET_NERVE_ANON(SaveDataHandleSequenceNoOperation);
        mSaveErrorSequence->startNewer();
        setNerve(GET_NERVE_ANON(SaveDataHandleSequenceErrorHandling));
        return;
    }

    if (MR::isFirstStep(this)) {
        mSaveDataHandler->storeUserFile(mWorkUserFile);
    }

    if (tryNoSave()) {
        return;
    }

    if (mIsCorrupted) {
        bool isErr = true;

        executeSaveFinish(&isErr, GET_NERVE_ANON(SaveDataHandleSequenceSaveConfirm));
    } else if (trySave()) {
        setNerve(GET_NERVE_ANON(SaveDataHandleSequenceSaveWindowDisappear));
    }
    // Saving... is followed by the done message (or an error's window).
    else if (MR::isFirstStep(this)) {
        mSysInfoWindowSave->setDimHandOver(SysInfoWindow::DimHandOver_Always);
    }
}

void SaveDataHandleSequence::exeSaveWindowDisappear() {
    bool isErr = false;

    if (!trySaveWindowDisappear(&isErr, GET_NERVE_ANON(SaveDataHandleSequenceSaveConfirm))) {
        return;
    }

    if (isErr) {
        return;
    }

    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceSaveDoneKeyWait));
}

void SaveDataHandleSequence::exeSaveDoneKeyWait() {
    if (!tryProcessDoneKeyWait("System_Save02")) {
        if (MR::isFirstStep(this) && mWindowFollows) {
            mSysInfoWindowSave->setDimHandOver(SysInfoWindow::DimHandOver_Always);
        }
        return;
    }

    mSucceeded = true;

    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
}

void SaveDataHandleSequence::exeSaveAllWithoutKeyWait() {
    if (tryNoSave()) {
        return;
    }

    if (mIsCorrupted) {
        bool isErr = true;

        executeSaveFinish(&isErr, GET_NERVE_ANON(SaveDataHandleSequenceSaveAllWithoutKeyWait));
    } else if (trySave()) {
        setNerve(GET_NERVE_ANON(SaveDataHandleSequenceSaveAllWithoutKeyWaitDisappear));
    }
}

void SaveDataHandleSequence::exeSaveAllWithoutKeyWaitDisappear() {
    bool isErr = false;

    if (!trySaveWindowDisappear(&isErr, GET_NERVE_ANON(SaveDataHandleSequenceSaveAllWithoutKeyWait))) {
        return;
    }

    if (isErr) {
        return;
    }

    mSucceeded = true;

    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
}

void SaveDataHandleSequence::exeSaveAllWithoutWindow() {
    if (tryNoSave()) {
        return;
    }

    if (mIsCorrupted) {
        bool isErr = true;

        executeSaveFinish(&isErr, GET_NERVE_ANON(SaveDataHandleSequenceSaveAllWithoutKeyWait));
    } else {
        bool isErr = false;

        if (!trySaveWithoutWindow(&isErr, GET_NERVE_ANON(SaveDataHandleSequenceSaveAllWithoutWindow))) {
            return;
        }

        if (isErr) {
            return;
        }

        mSucceeded = true;

        setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
    }
}

// The save, then its copies: the first that can be read. With none there, a console save an earlier version left
// (the importer's, given at the start) is converted once and written at once as Nebula.sav. Nothing there starts new;
// only damaged files, and the player is asked.
void SaveDataHandleSequence::exePreLoad() {
    if (MR::isFirstStep(this) && mPreLoadResume) {
        // Back from the stuck read's question: the same read is waited for, not asked again.
        mPreLoadResume = false;
    } else if (MR::isFirstStep(this)) {
        if (!mSaveDataHandler->requestLoadSaveData(mSaveCopyLoading)) {
            mSaveCopyLoading = 0;
            // SV3: no copy could be read whole, but files of the damaged ones pass their own checks: those are the
            // save, the player is told, and the rest of the files start empty. The damaged copies stay on the drive (the
            // host keeps the file as Nebula.sav.1 at the next write).
            if (mSaveDamaged && mSaveDataHandler->acceptSalvage()) {
                mSaveDamaged = false;
                mSucceeded = true;
                mPreLoadState = 1;
                mNerveAfterNotice = GET_NERVE_ANON(SaveDataHandleSequenceNoOperation);
                setNerve(GET_NERVE_ANON(SaveDataHandleSequencePreLoadRestored));
                return;
            }
            // Dev Mode's preset first: its folder is its own, never the player's, so no import is meant for it.
            // Neither is a session's (save.session): the start's console save is the player's.
            if (!mSaveDamaged && !luma::save::sessionOn() &&
                (NebulaPresetSave::start(mSaveDataHandler) || mSaveDataHandler->acceptStartImport())) {
                mSucceeded = true;
                mPreLoadState = 1;
                if (!mIsNoSaveMode && !mIsCorrupted) {
                    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceQuietSave));
                } else {
                    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
                }
                return;
            }
            mPreLoadState = 2;
            if (mSaveDamaged) {
                mSaveDamaged = false;
                mNerveForError = GET_NERVE_ANON(SaveDataHandleSequenceNoOperation);
                mSaveErrorSequence->startDamaged();
                setNerve(GET_NERVE_ANON(SaveDataHandleSequenceErrorHandling));
            } else {
                mSucceeded = true;
                setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
            }
            return;
        }
    }

    if (!mSaveDataHandler->isDone()) {
        // SV8: the drive has not answered the read for SaveDataHandler::cStuckNs. Not damage, and not no save: the
        // player chooses to wait on or to play without saving (nothing is written over a save that could not be read).
        if (mSaveDataHandler->isLoadStuck()) {
            setNerve(GET_NERVE_ANON(SaveDataHandleSequencePreLoadStuck));
        }
        return;
    }

    const SaveRequest::Result result = mSaveDataHandler->getLastResult();

    if (result == SaveRequest::Result_Done) {
        setNerve(GET_NERVE_ANON(SaveDataHandleSequencePreLoadDone));
    } else if (result == SaveRequest::Result_Held) {
        // The save is there and cannot be read now: not damage and not no save. The player tries again or plays without
        // saving (exePreLoadStuck), and nothing is written over it.
        nebula_log("save: the save cannot be read now\n");
        setNerve(GET_NERVE_ANON(SaveDataHandleSequencePreLoadStuck));
    } else {
        if (result != SaveRequest::Result_NoFile) {
            mSaveDamaged = true;
        }
        tryNextSaveCopy();
    }
}

void SaveDataHandleSequence::tryNextSaveCopy() {
    mSaveCopyLoading++;
    setNerve(GET_NERVE_ANON(SaveDataHandleSequencePreLoad));
}

void SaveDataHandleSequence::exePreLoadDone() {
    if (!mSaveDataHandler->acceptLoaded()) {
        if (mSaveDataHandler->getNewerFormat() != 0) {
            // A newer Nebula's save: its copies are older progress, and a save from them would replace it. Nothing is
            // read; the player is told, and the game does not save.
            mSaveCopyLoading = 0;
            mSaveDamaged = false;
            mSaveIsNewer = true;
            mPreLoadState = 2;
            mNerveForError = GET_NERVE_ANON(SaveDataHandleSequenceNoOperation);
            mSaveErrorSequence->startNewer();
            setNerve(GET_NERVE_ANON(SaveDataHandleSequenceErrorHandling));
            return;
        }
        mSaveDamaged = true;
        tryNextSaveCopy();
    } else {
        // SV2: read from a copy (Nebula.sav damaged or gone), or with files salvaged from a damaged newer copy: the
        // player is told before playing, with when the restored save was made.
        const bool restored = mSaveCopyLoading > 0 || mSaveDataHandler->getRestoredNum() != 0;
        mSaveCopyLoading = 0;
        mSaveDamaged = false;
        mSucceeded = true;
        mPreLoadState = 1;

        // An older form's save (a version 4 Nebula.sav): its files, converted, written at once as Nebula.sav, so the
        // next start reads them as they are.
        const Nerve* pNext = GET_NERVE_ANON(SaveDataHandleSequenceNoOperation);
        if (mSaveDataHandler->wasConverted() && !mIsNoSaveMode && !mIsCorrupted) {
            pNext = GET_NERVE_ANON(SaveDataHandleSequenceQuietSave);
        }
        if (restored) {
            mNerveAfterNotice = pNext;
            setNerve(GET_NERVE_ANON(SaveDataHandleSequencePreLoadRestored));
            return;
        }
        setNerve(pNext);
    }
}

// RC5: the current file's Power Stars, as the save about to be asked holds them (a file not made yet: none).
void SaveDataHandleSequence::tellPowerStarsOfSave() {
    const bool inPlay = mCurrentUserFile != nullptr && mCurrentUserFile->isCreated();
    mSaveDataHandler->setPowerStarsOfSave(inPlay ? mCurrentUserFile->getPowerStarNum() : -1);
}

// SV8: the read is still with the host, or it ended because the file cannot be read now. Yes waits on (another
// SaveDataHandler::cStuckNs before asking again) or reads the held file again; No plays on without saving: every save
// says it could not be made, and nothing is written over the save on the drive. A read that ends while the question is up
// is taken whichever the answer.
void SaveDataHandleSequence::exePreLoadStuck() {
    const bool held = mSaveDataHandler->isDone() && mSaveDataHandler->getLastResult() == SaveRequest::Result_Held;
    if (MR::isFirstStep(this)) {
        NebulaText::get(sNoticeText, static_cast< s32 >(sizeof(sNoticeText) / sizeof(sNoticeText[0])),
                        held ? "SaveHeld" : "SaveLoadStuck");
        mSysInfoWindowConfirm->appearYesNoWithText(sNoticeText);
        MR::startSystemSE("SE_SY_SAVE_CONFIRM_INFO");
    }

    if (!MR::isDead(mSysInfoWindowConfirm)) {
        return;
    }

    // A read that ended while the question was up is taken whichever the answer. A held file's read is made again; one
    // still with the host is waited for.
    if (mSysInfoWindowConfirm->isSelectedYes() || (mSaveDataHandler->isDone() && !held)) {
        mSaveDataHandler->keepWaiting();
        mPreLoadResume = !held;
        setNerve(GET_NERVE_ANON(SaveDataHandleSequencePreLoad));
        return;
    }

    nebula_log("save: the player plays on without saving while the save cannot be read\n");
    mSaveCopyLoading = 0;
    mSaveDamaged = false;
    mSaveUnread = true;
    mSucceeded = true;
    mPreLoadState = 2;
    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
}

// SV2: "restored from a backup", and when the newest of its files was last saved (each user file's config keeps it).
void SaveDataHandleSequence::exePreLoadRestored() {
    if (MR::isFirstStep(this)) {
        if (sTimeScratch == nullptr) {
            sTimeScratch = new UserFile();
        }
        NebulaCalendar::SaveTime newest = 0;
        for (s32 user = 1; user <= 6; user++) {
            restoreUserFileConfigData(sTimeScratch, user);
            if (sTimeScratch->isCreated()) {
                const NebulaCalendar::SaveTime time = sTimeScratch->getLastModified();
                newest = time > newest ? time : newest;
            }
        }
        s32 length = NebulaText::get(sNoticeText, static_cast< s32 >(sizeof(sNoticeText) / sizeof(sNoticeText[0])), "SaveRestored");
        if (newest > 0) {
            const NebulaCalendar::Date date = NebulaCalendar::toDate(newest);
            char when[48];
            nebula_snprintf(when, sizeof(when), "\n%04d-%02d-%02d %02d:%02d", static_cast< int >(date.mYear),
                            static_cast< int >(date.mMonth), static_cast< int >(date.mDay), static_cast< int >(date.mHour),
                            static_cast< int >(date.mMinute));
            appendAscii(&length, when);
        }
        nebula_log("save: restored from a backup (%u file(s) salvaged); the player is told\n", mSaveDataHandler->getRestoredNum());
        mSysInfoWindowConfirm->appearKeyWithText(sNoticeText);
        MR::startSystemSE("SE_SY_SAVE_CONFIRM_INFO");
    }

    if (!MR::isDead(mSysInfoWindowConfirm)) {
        return;
    }

    const Nerve* pNext = mNerveAfterNotice;
    if (pNext == nullptr) {
        pNext = GET_NERVE_ANON(SaveDataHandleSequenceNoOperation);
    }
    mNerveAfterNotice = nullptr;
    setNerve(pNext);
}

void SaveDataHandleSequence::exeNoSaveConfirmRemind() {
    bool isSelectedYes = false;

    if (!tryConfirm("ConfirmEndGame", &isSelectedYes)) {
        // No asks the save's question again.
        if (MR::isFirstStep(this)) {
            mSysInfoWindowConfirm->setDimHandOver(SysInfoWindow::DimHandOver_No);
        }
        return;
    }

    if (isSelectedYes) {
        mSucceeded = true;

        setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));
    } else {
        setNerve(GET_NERVE_ANON(SaveDataHandleSequenceSaveConfirm));
    }
}

void SaveDataHandleSequence::exeErrorHandling() {
    mSaveErrorSequence->update();

    if (!mSaveErrorSequence->mIsDead) {
        return;
    }

    syncNoSaveFlagsFromErrorSequence();
    setNerve(mNerveForError);

    mNerveForError = nullptr;
}

GameDataHolder* SaveDataHandleSequence::getHolder() {
    return mCurrentUserFile->mGameDataHolder;
}

UserFile* SaveDataHandleSequence::getCurrentUserFile() {
    return mCurrentUserFile;
}

UserFile* SaveDataHandleSequence::getBackupUserFile() {
    return mBackupUserFile;
}

void SaveDataHandleSequence::restoreUserFileConfigData(UserFile* pUserFile, int index) {
    const SaveFileId file = {SaveFileId::Kind_Config, index};
    u32 size;
    const u8* const pData = mSaveDataHandler->getFile(file, &size);
    pUserFile->loadFromConfigDataBinary(file, pData, size);
}

void SaveDataHandleSequence::restoreUserFileGameData(UserFile* pUserFile, int index, bool isPlayerMario) {
    const SaveFileId file = {isPlayerMario ? SaveFileId::Kind_Mario : SaveFileId::Kind_Luigi, index};
    u32 size;
    const u8* const pData = mSaveDataHandler->getFile(file, &size);
    pUserFile->loadFromGameDataBinary(file, pData, size);

    pUserFile->mIsPlayerMario = isPlayerMario;
}

bool SaveDataHandleSequence::trySave() {
    if (MR::isFirstStep(this)) {
        // A save that could not be read (SV8, the player chose to play on): nothing is written over it.
        if (!mSaveUnread) {
            tellPowerStarsOfSave();
            mSaveDataHandler->requestSaveSaveData();
        }
        mSysInfoWindowSave->appear("System_Save01", SysInfoWindow::Type_Blocking, SysInfoWindow::TextPos_Center, SysInfoWindow::MessageType_System);
    }

    if (MR::isDead(mSaveIcon) && mSysInfoWindowSave->isWait()) {
        mSaveIcon->appear();
    }

    if (MR::isGreaterStep(this, 20)) {
        MR::startSystemLevelSE("SE_SY_LV_SAVING");
    }

    // The window has come up, so it does not flash.
    if (mSysInfoWindowSave->isWait() && (mSaveUnread || mSaveDataHandler->isDone())) {
        return true;
    }

    return false;
}

bool SaveDataHandleSequence::trySaveWindowDisappear(bool* pIsErr, const Nerve* pNerveForError) {
    if (MR::isFirstStep(this)) {
        mSaveIcon->kill();
        mSysInfoWindowSave->disappear();
    }

    if (MR::isDead(mSysInfoWindowSave)) {
        return executeSaveFinish(pIsErr, pNerveForError);
    }

    return false;
}

bool SaveDataHandleSequence::trySaveWithoutWindow(bool* pIsErr, const Nerve* pNerveForError) {
    if (MR::isFirstStep(this) && !mSaveUnread) {
        tellPowerStarsOfSave();
        mSaveDataHandler->requestSaveSaveData();
    }

    if (mSaveUnread || mSaveDataHandler->isDone()) {
        return executeSaveFinish(pIsErr, pNerveForError);
    }

    return false;
}

bool SaveDataHandleSequence::tryConfirm(const char* pSystemMessageId, bool* pIsSelectedYes) {
    if (MR::isFirstStep(this)) {
        mSucceeded = false;

        mSysInfoWindowConfirm->appear(pSystemMessageId, SysInfoWindow::Type_YesNo, SysInfoWindow::TextPos_Center, SysInfoWindow::MessageType_System);
        MR::startSystemSE("SE_SY_SAVE_CONFIRM_INFO");
    }

    if (MR::isDead(mSysInfoWindowConfirm)) {
        *pIsSelectedYes = mSysInfoWindowConfirm->isSelectedYes();

        return true;
    }

    return false;
}

bool SaveDataHandleSequence::tryProcessDoneKeyWait(const char* pSystemMessageId) {
    if (MR::isFirstStep(this)) {
        mSysInfoWindowSave->appear(pSystemMessageId, SysInfoWindow::Type_Key, SysInfoWindow::TextPos_Center, SysInfoWindow::MessageType_System);
    }

    if (MR::isDead(mSysInfoWindowSave)) {
        return true;
    }

    return false;
}

// Nothing is ever written over a newer Nebula's save, whatever asks (N-01: a file made, erased or copied at the file select did, after a
// question about a damaged file). exeSave has said so before it comes here.
bool SaveDataHandleSequence::tryNoSave() {
    if (mIsNoSaveMode || mSaveIsNewer) {
        setNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation));

        mSucceeded = true;

        return true;
    }

    return false;
}

bool SaveDataHandleSequence::isEnablePointer() const {
    if (isNerve(GET_NERVE_ANON(SaveDataHandleSequenceNoOperation)) || isNerve(GET_NERVE_ANON(SaveDataHandleSequencePreLoad)) ||
        isNerve(GET_NERVE_ANON(SaveDataHandleSequencePreLoadDone))) {
        return false;
    }

    return true;
}

bool SaveDataHandleSequence::executeSaveFinish(bool* pIsErr, const Nerve* pNerveForError) {
    SaveRequest::Result result = mSaveUnread ? SaveRequest::Result_Failed : mSaveDataHandler->getLastResult();

    if (mIsCorrupted) {
        result = SaveRequest::Result_Corrupted;
    }

    if (result == SaveRequest::Result_Done) {
        MR::startSystemSE("SE_SY_SAVE_SUCCESS");

        *pIsErr = false;
        mIsCorrupted = false;
        // A save is on the disk now as the memory holds it, whatever the start read (a new NAND reads none): quiet
        // saves (a mod's FORGET, a file offered) may write from here on.
        mPreLoadState = 1;

        return true;
    }

    *pIsErr = true;

    MR::startSystemSE("SE_SY_SAVE_FAILURE");

    if (result == SaveRequest::Result_Corrupted) {
        mNerveForError = pNerveForError;

        mSaveErrorSequence->startDamaged();
        setNerve(GET_NERVE_ANON(SaveDataHandleSequenceErrorHandling));

        return true;
    }

    if (tryUnrecoverableError(result)) {
        return true;
    }

    mNerveForError = GET_NERVE_ANON(SaveDataHandleSequenceNoOperation);

    mSaveErrorSequence->startSaveFailed();
    setNerve(GET_NERVE_ANON(SaveDataHandleSequenceErrorHandling));

    return true;
}

void SaveDataHandleSequence::syncNoSaveFlagsFromErrorSequence() {
    bool isResultFileCorrupted = mSaveErrorSequence->isResultFileCorrupted();

    mIsCorrupted = isResultFileCorrupted;
    mIsNoSaveMode = isResultFileCorrupted;
}
