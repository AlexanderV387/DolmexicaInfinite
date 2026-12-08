#include "pausecontrollers.h"

#include <assert.h>

#include <prism/mugenanimationreader.h>
#include <prism/mugenanimationhandler.h>
#include <prism/screeneffect.h>
#include <prism/system.h>

#include "playerdefinition.h"
#include "fightui.h"
#include "mugenstagehandler.h"
#include "stage.h"
#include "mugenexplod.h"
#include "config.h"

#define SUPERPAUSE_DARKENING_Z 30
#define SUPERPAUSE_Z 52

typedef struct {
	int mIsActive;
	DreamPlayer* mPlayer;

	int mNow;
	int mDuration;
	int mWasFinishedThisFrame;

	int mBufferTimeForCommandsDuringPauseEnd;
	int mMoveTime;
	int mIsPausingBG;

	int mHasAnimation;
	MugenAnimationHandlerElement* mMugenAnimationElement;

	Position mAnimationReferencePosition;

	int mIsDarkening;
	AnimationHandlerElement* mDarkeningAnimationElement;

	float mPlayer2DefenseMultiplier;

	int mIsSettingPlayerUnhittable;
} SuperPauseControllerData;

typedef struct {
	int mIsActive;
	DreamPlayer* mPlayer;

	int mNow;
	int mDuration;
	int mWasFinishedThisFrame;

	int mBufferTimeForCommandsDuringPauseEnd;
	int mMoveTime;
	int mIsPausingBG;
} PauseControllerData;

static struct {
	SuperPauseControllerData mSuperPause;
	PauseControllerData mPause;
} gPauseControllerData;

static void loadPauseControllerHandler(void*) {
	setProfilingSectionMarkerCurrentFunction();

	gPauseControllerData.mSuperPause.mIsActive = 0;
	gPauseControllerData.mSuperPause.mWasFinishedThisFrame = 0;
	gPauseControllerData.mPause.mIsActive = 0;
	gPauseControllerData.mPause.mWasFinishedThisFrame = 0;
}

static void setSuperPauseInactive();
static void setPauseInactive();

static void updateSuperPause() {
	gPauseControllerData.mSuperPause.mWasFinishedThisFrame = 0;
	if (!gPauseControllerData.mSuperPause.mIsActive) return;

	if (gPauseControllerData.mSuperPause.mNow >= gPauseControllerData.mSuperPause.mDuration)
	{
		setSuperPauseInactive();
		gPauseControllerData.mSuperPause.mWasFinishedThisFrame = 1;
	}
	gPauseControllerData.mSuperPause.mNow++;
}

static void updatePause() {
	gPauseControllerData.mPause.mWasFinishedThisFrame = 0;
	if (!gPauseControllerData.mPause.mIsActive) return;
	if (gPauseControllerData.mSuperPause.mIsActive) return;

	if (gPauseControllerData.mPause.mNow >= gPauseControllerData.mPause.mDuration)
	{
		setPauseInactive();
		gPauseControllerData.mPause.mWasFinishedThisFrame = 1;
	}
	gPauseControllerData.mPause.mNow++;
}

static void updatePauseControllerHandler(void*) {
	setProfilingSectionMarkerCurrentFunction();
	updateSuperPause();
	updatePause();
}

ActorBlueprint getPauseControllerHandler() {
	return makeActorBlueprint(loadPauseControllerHandler, NULL, updatePauseControllerHandler);
}

static void removeSuperPauseVisuals() {
	if (gPauseControllerData.mSuperPause.mHasAnimation) {
		removeMugenAnimation(gPauseControllerData.mSuperPause.mMugenAnimationElement);
		gPauseControllerData.mSuperPause.mHasAnimation = 0;
	}
	if (gPauseControllerData.mSuperPause.mIsDarkening) {
		removeHandledAnimation(gPauseControllerData.mSuperPause.mDarkeningAnimationElement);
		gPauseControllerData.mSuperPause.mIsDarkening = 0;
	}
}

// A SuperPause while one is on (or ending this tick) starts it again with
// its own values, as in MUGEN and Ikemen (setSuperPauseTime): it used to
// end it instead. New Kyouki's 4200 calls one every tick for 86 ticks: on
// and off, his trapped opponent was not held and fell to the ground, where
// the hyper's last projectile took all his life (in MUGEN 1.1, 97).
int setDreamSuperPauseActiveAndReturnIfWorked(DreamPlayer * tPlayer)
{
	if (gPauseControllerData.mSuperPause.mIsActive) {
		removeSuperPauseVisuals();
	}
	gPauseControllerData.mSuperPause.mWasFinishedThisFrame = 0;
	gPauseControllerData.mSuperPause.mIsActive = 1;
	gPauseControllerData.mSuperPause.mPlayer = tPlayer;
	return 1;
}

int isDreamSuperPauseActive()
{
	return gPauseControllerData.mSuperPause.mIsActive;
}

int getDreamSuperPauseTimeSinceStart()
{
	return gPauseControllerData.mSuperPause.mNow;
}

DreamPlayer* getDreamSuperPauseOwner()
{
	return gPauseControllerData.mSuperPause.mPlayer;
}

static void setSuperPauseInactive() {
	if (!gPauseControllerData.mSuperPause.mIsActive) return;

	if (gPauseControllerData.mSuperPause.mHasAnimation) {
		removeMugenAnimation(gPauseControllerData.mSuperPause.mMugenAnimationElement);
	}
	if (gPauseControllerData.mSuperPause.mIsDarkening) {
		removeHandledAnimation(gPauseControllerData.mSuperPause.mDarkeningAnimationElement);
	}
	gPauseControllerData.mSuperPause.mIsActive = 0;

	if (!isDreamAnyPauseActive()) {
		setPlayersSpeed(1);
		setExplodsSpeed(1);
		setDreamMugenStageHandlerSpeed(1);
	}
}

void setDreamSuperPauseTime(DreamPlayer* /*tPlayer*/, int tTime)
{
	gPauseControllerData.mSuperPause.mNow = 1;
	gPauseControllerData.mSuperPause.mDuration = tTime;
}

void setDreamSuperPauseBufferTimeForCommandsDuringPauseEnd(DreamPlayer* /*tPlayer*/, int tBufferTime)
{
	gPauseControllerData.mSuperPause.mBufferTimeForCommandsDuringPauseEnd = tBufferTime;
}

int getDreamSuperPauseMoveTime()
{
	return gPauseControllerData.mSuperPause.mMoveTime;
}

void setDreamSuperPauseMoveTime(DreamPlayer* /*tPlayer*/, int tMoveTime)
{
	gPauseControllerData.mSuperPause.mMoveTime = tMoveTime;
}

void setDreamSuperPauseIsPausingBG(DreamPlayer* /*tPlayer*/, int tIsPausingBG)
{
	if (tIsPausingBG) {
		setDreamMugenStageHandlerSpeed(0);
	}
	gPauseControllerData.mSuperPause.mIsPausingBG = tIsPausingBG;
}

void setDreamSuperPauseAnimation(DreamPlayer* tPlayer, int tIsInPlayerFile, int tAnimationNumber)
{
	if (tAnimationNumber == -1) {
		gPauseControllerData.mSuperPause.mHasAnimation = 0;
		return;
	}

	MugenAnimation* animation;
	MugenSpriteFile* sprites;
	float baseScale;
	if (tIsInPlayerFile) {
		if (!doesPlayerHaveAnimationHimself(tPlayer, tAnimationNumber)) {
			gPauseControllerData.mSuperPause.mHasAnimation = 0;
			return;
		}
		animation = getPlayerAnimation(tPlayer, tAnimationNumber);
		sprites = getPlayerSprites(tPlayer);
		baseScale = getPlayerToCameraScale(tPlayer);
	}
	else {
		animation = getDreamFightEffectAnimation(tAnimationNumber);
		sprites = getDreamFightEffectSprites();
		baseScale = (getScreenSize().y / float(getDreamUICoordinateP())) * getDreamUIFightFXScale();
	}

	gPauseControllerData.mSuperPause.mHasAnimation = 1;
	gPauseControllerData.mSuperPause.mMugenAnimationElement = addMugenAnimation(animation, sprites, Vector3D(0, 0, 0));
	setMugenAnimationBasePosition(gPauseControllerData.mSuperPause.mMugenAnimationElement, &gPauseControllerData.mSuperPause.mAnimationReferencePosition);
	setMugenAnimationCameraPositionReference(gPauseControllerData.mSuperPause.mMugenAnimationElement, getDreamMugenStageHandlerCameraPositionReference());
	setMugenAnimationBaseDrawScale(gPauseControllerData.mSuperPause.mMugenAnimationElement, baseScale);
	setMugenAnimationCameraEffectPositionReference(gPauseControllerData.mSuperPause.mMugenAnimationElement, getDreamMugenStageHandlerCameraEffectPositionReference());
	setMugenAnimationCameraScaleReference(gPauseControllerData.mSuperPause.mMugenAnimationElement, getDreamMugenStageHandlerCameraZoomReference());
}

void setDreamSuperPauseSound(DreamPlayer* tPlayer, int tIsInPlayerFile, int tSoundGroup, int tSoundItem)
{
	MugenSounds* soundFile;
	if (tIsInPlayerFile) {
		soundFile = getPlayerSounds(tPlayer);
	}
	else {
		soundFile = getDreamCommonSounds();
	}

	tryPlayMugenSoundAdvanced(soundFile, tSoundGroup, tSoundItem, getPlayerMidiVolumeForPrism(tPlayer));
}

void setDreamSuperPausePosition(DreamPlayer* tPlayer, float tX, float tY, int tCoordinateP)
{
	int isPlayerFacingRight = getPlayerIsFacingRight(tPlayer);
	if (!isPlayerFacingRight) tX *= -1;

	const auto superPauseOffset = transformDreamCoordinatesVector2D(Vector2D(tX, tY), tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());
	const auto playerPosition = getDreamStageCoordinateSystemOffset(getDreamMugenStageHandlerCameraCoordinateP()) + getPlayerPosition(tPlayer, getDreamMugenStageHandlerCameraCoordinateP());
	gPauseControllerData.mSuperPause.mAnimationReferencePosition = (superPauseOffset + playerPosition).xyz(SUPERPAUSE_Z);
}

void setDreamSuperPauseDarkening(DreamPlayer* /*tPlayer*/, int tIsDarkening)
{
	gPauseControllerData.mSuperPause.mIsDarkening = tIsDarkening;
	if (tIsDarkening) {
		const auto sz = getScreenSize();
		const auto margin = getDreamScreenSideMargin(sz.x);
		gPauseControllerData.mSuperPause.mDarkeningAnimationElement = playOneFrameAnimationLoop(Vector3D(-margin, 0, SUPERPAUSE_DARKENING_Z), getEmptyWhiteTextureReference());
		setAnimationSize(gPauseControllerData.mSuperPause.mDarkeningAnimationElement, Vector3D(sz.x + 2 * margin, sz.y, 1), Vector3D(0, 0, 0));
		setAnimationTransparency(gPauseControllerData.mSuperPause.mDarkeningAnimationElement, 0.7f);
		setAnimationColor(gPauseControllerData.mSuperPause.mDarkeningAnimationElement, 0.0f, 0.0f, 0.1f);
	}
}

void setDreamSuperPausePlayer2DefenseMultiplier(DreamPlayer* tPlayer, float tMultiplier)
{
	if (!tMultiplier) {
		gPauseControllerData.mSuperPause.mPlayer2DefenseMultiplier = getDreamSuperTargetDefenseMultiplier();
	}
	else {
		gPauseControllerData.mSuperPause.mPlayer2DefenseMultiplier = tMultiplier;
	}
	setPlayerTargetsSuperDefenseMultiplier(tPlayer, gPauseControllerData.mSuperPause.mPlayer2DefenseMultiplier);
}

void setDreamSuperPausePowerToAdd(DreamPlayer* tPlayer, int tPowerToAdd)
{
	addPlayerPower(tPlayer, tPowerToAdd);
}

// The one pausing cannot be hit for the pause and the tick after (it
// starts the next tick), as in Ikemen.
void setDreamSuperPausePlayerUnhittability(DreamPlayer* tPlayer, int tIsUnhittable)
{
	gPauseControllerData.mSuperPause.mIsSettingPlayerUnhittable = tIsUnhittable;
	if (!tIsUnhittable) return;
	const auto duration = gPauseControllerData.mSuperPause.mDuration;
	tPlayer->mUnhittableTime = duration + (duration > 0 ? 1 : 0);
}

void setDreamPauseTime(DreamPlayer* /*tPlayer*/, int tTime)
{
	gPauseControllerData.mPause.mNow = 1;
	gPauseControllerData.mPause.mDuration = tTime;
}

void setDreamPauseBufferTimeForCommandsDuringPauseEnd(DreamPlayer * /*tPlayer*/, int tBufferTime)
{
	gPauseControllerData.mPause.mBufferTimeForCommandsDuringPauseEnd = tBufferTime;

}

int getDreamPauseMoveTime()
{
	return gPauseControllerData.mPause.mMoveTime;
}

void setDreamPauseMoveTime(DreamPlayer* /*tPlayer*/, int tMoveTime)
{
	gPauseControllerData.mPause.mMoveTime = tMoveTime;
}

void setDreamPauseIsPausingBG(DreamPlayer* /*tPlayer*/, int tIsPausingBG)
{
	if (tIsPausingBG) {
		setDreamMugenStageHandlerSpeed(0);
	}
	gPauseControllerData.mPause.mIsPausingBG = tIsPausingBG;
}

// As SuperPause: a Pause while one is on starts it again (in MUGEN the
// last one called is the one that counts).
int setDreamPauseActiveAndReturnIfWorked(DreamPlayer * tPlayer)
{
	gPauseControllerData.mPause.mWasFinishedThisFrame = 0;
	gPauseControllerData.mPause.mIsActive = 1;
	gPauseControllerData.mPause.mPlayer = tPlayer;
	return 1;
}

static void setPauseInactive() {
	if (!gPauseControllerData.mPause.mIsActive) return;

	gPauseControllerData.mPause.mIsActive = 0;

	if (!isDreamAnyPauseActive()) {
		setPlayersSpeed(1);
		setExplodsSpeed(1);
		setDreamMugenStageHandlerSpeed(1);
	}
}

int isDreamPauseActive()
{
	return gPauseControllerData.mPause.mIsActive;
}

int getDreamPauseTimeSinceStart()
{
	return gPauseControllerData.mPause.mNow;
}

DreamPlayer* getDreamPauseOwner()
{
	return gPauseControllerData.mPause.mPlayer;
}

int isDreamAnyPauseActive()
{
	return isDreamSuperPauseActive() || isDreamPauseActive();
}