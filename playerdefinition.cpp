#include "playerdefinition.h"

#include <vector>
#include <math.h>
#include <assert.h>
#include <string.h>
#include <algorithm>

#include <prism/file.h>
#include <prism/physicshandler.h>
#include <prism/log.h>
#include <prism/system.h>
#include <prism/timer.h>
#include <prism/math.h>
#include <prism/mugendefreader.h>
#include <prism/mugenanimationreader.h>
#include <prism/mugenanimationhandler.h>
#include <prism/mugentexthandler.h>
#include <prism/screeneffect.h>
#include <prism/input.h>
#include <prism/soundeffect.h>
#include <prism/collisionhandler.h>

#include "mugencommandreader.h"
#include "mugenstatereader.h"
#include "mugencommandhandler.h"
#include "mugenstatehandler.h"
#include "playerhitdata.h"
#include "projectile.h"
#include "mugenlog.h"
#include "loadprofile.h"

#include "stage.h"
#include "fightui.h"
#include "mugenstagehandler.h"
#include "gamelogic.h"
#include "ai.h"
#include "collision.h"
#include "mugensound.h"
#include "mugenanimationutilities.h"
#include "mugenexplod.h"
#include "pausecontrollers.h"
#include "config.h"
#include "mugenassignmentevaluator.h"

#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
#include <malloc.h>
#include <3ds.h>
#include <prism/mugenspritefilereader.h>
extern "C" {
	extern uint32_t __ctru_heap_size;
}
#endif
#ifdef __3DS__
#include <3ds.h>
namespace prism {
	void setN3DSSoundFileShare(float tShare);   // 3ds/soundeffect_3ds.cpp
	void setN3DSTextureLoadReserve(size_t tReserve);   // 3ds/texture_3ds.cpp
}
#endif

using namespace std;

#define SPRITE_PRIORITY_MIN -10
#define SPRITE_PRIORITY_MAX 10
#define SHADOW_Z 32
#define REFLECTION_Z 33
#define DUST_Z 47
#define WIDTH_LINE_Z 48
#define CENTER_POINT_Z 49
#define PLAYER_DEBUG_TEXT_Z 79

static struct {
	DreamPlayerHeader mPlayerHeader[2];
	DreamPlayer mPlayers[2];
	int mUniqueIDCounter;
	int mIsInTrainingMode;
	int mIsCollisionDebugActive;
	MemoryStack* mMemoryStack;
	int mIsLoading;
	int mHasLoadedSprites;

	List mAllPlayers; // contains DreamPlayer
	std::set<DreamPlayer*> mAllProjectiles;
	std::unordered_map<int, DreamPlayer> mHelperStore;

	// Chosen on the select screen (0: none), over what the game mode sets.
	int mSelectedPalette[2];
	int mSelectedAILevel[2];
} gPlayerDefinition;

static std::pair<int, int> getPlayerStableOrderKey(const DreamPlayer* p)
{
	return std::make_pair(p->mHelperIDInStore, p->mRootID);
}

bool DreamPlayerTargetStableOrder::operator()(const std::pair<int, DreamPlayer*>& a, const std::pair<int, DreamPlayer*>& b) const
{
	if (a.first != b.first) return a.first < b.first;
	return getPlayerStableOrderKey(a.second) < getPlayerStableOrderKey(b.second);
}

static void loadPlayerHeaderFromScript(DreamPlayerHeader* tHeader, MugenDefScript* tScript) {
	getMugenDefStringOrDefault(tHeader->mConstants.mName, tScript, "info", "name", "Character");
	getMugenDefStringOrDefault(tHeader->mConstants.mDisplayName, tScript, "info", "displayname", tHeader->mConstants.mName);
	getMugenDefStringOrDefault(tHeader->mConstants.mVersion, tScript, "info", "versiondate", "09,09,2017");
	getMugenDefStringOrDefault(tHeader->mConstants.mMugenVersion, tScript, "info", "mugenversion", "1.1");
	getMugenDefStringOrDefault(tHeader->mConstants.mAuthor, tScript, "info", "author", "John Doe");
	getMugenDefStringOrDefault(tHeader->mConstants.mPaletteDefaults, tScript, "info", "pal.defaults", "1");

	tHeader->mConstants.mLocalCoordinates = getMugenDefVectorIOrDefault(tScript, "info", "localcoord", Vector3DI(320, 240, 0));
	if (!tHeader->mConstants.mLocalCoordinates.x) tHeader->mConstants.mLocalCoordinates.x = 320;
	if (!tHeader->mConstants.mLocalCoordinates.y) tHeader->mConstants.mLocalCoordinates.y = 240;
}

static void loadOptionalStateFiles(MugenDefScript* tScript, char* tPath, DreamPlayer* tPlayer) {
	char file[200];
	char scriptPath[1024];
	char name[100];

	int i;
	for (i = 0; i < 100; i++) {
		sprintf(name, "st%d", i);
		getMugenDefStringOrDefault(file, tScript, "files", name, "");
		sprintf(scriptPath, "%s%s", tPath, file);
		if (!isFile(scriptPath)) continue;
		
		loadDreamMugenStateDefinitionsFromFile(&tPlayer->mHeader->mFiles.mConstants.mStates, scriptPath);
		logMemoryState();
	}
}

static void setPlayerFaceDirection(DreamPlayer* p, FaceDirection tDirection);

static void setPlayerExternalDependencies(DreamPlayer* tPlayer) {
	tPlayer->mPhysicsElement = addToPhysicsHandler(getDreamPlayerStartingPositionInCameraCoordinates(tPlayer->mRootID).xyz(0.0));
	setPlayerPhysics(tPlayer, MUGEN_STATE_PHYSICS_STANDING);
	setPlayerStateMoveType(tPlayer, MUGEN_STATE_MOVE_TYPE_IDLE);
	setPlayerStateType(tPlayer, MUGEN_STATE_TYPE_STANDING);

	const auto p = getDreamStageCoordinateSystemOffset(getDreamMugenStageHandlerCameraCoordinateP()).xyz(calculateSpriteZFromSpritePriority(0, tPlayer->mRootID, 0));
	tPlayer->mActiveAnimations = &tPlayer->mHeader->mFiles.mAnimations;
	tPlayer->mAnimationElement = addMugenAnimation(getMugenAnimation(&tPlayer->mHeader->mFiles.mAnimations, 0), gPlayerDefinition.mIsLoading ? NULL : &tPlayer->mHeader->mFiles.mSprites, p);
	setMugenAnimationDrawScale(tPlayer->mAnimationElement, tPlayer->mHeader->mFiles.mConstants.mSizeData.mScale * getPlayerToCameraScale(tPlayer));
	setMugenAnimationCameraEffectPositionReference(tPlayer->mAnimationElement, getDreamMugenStageHandlerCameraEffectPositionReference());
	setMugenAnimationCameraScaleReference(tPlayer->mAnimationElement, getDreamMugenStageHandlerCameraZoomReference());
	setMugenAnimationBasePosition(tPlayer->mAnimationElement, getHandledPhysicsPositionReference(tPlayer->mPhysicsElement));
	setMugenAnimationCameraPositionReference(tPlayer->mAnimationElement, getDreamMugenStageHandlerCameraPositionReference());
	setMugenAnimationAttackCollisionActive(tPlayer->mAnimationElement, getDreamPlayerAttackCollisionList(tPlayer), playerReversalHitCB, tPlayer, getPlayerHitDataReference(tPlayer));
	setMugenAnimationPassiveCollisionActive(tPlayer->mAnimationElement, getDreamPlayerPassiveCollisionList(tPlayer), playerHitCB, tPlayer, getPlayerHitDataReference(tPlayer));
	tPlayer->mRegisteredStateMachine = registerDreamMugenStateMachine(&tPlayer->mHeader->mFiles.mConstants.mStates, tPlayer);
}

static int getPlayerRandomPaletteIndex(MugenDefScript* tScript) {
	std::vector<int> possibleValues;
	static const auto MAXIMUM_PALETTE_AMOUNT = 16;
	for (int i = 0; i <= MAXIMUM_PALETTE_AMOUNT; i++) {
		const auto str = std::string("pal").append(std::to_string(i));
		if (isMugenDefStringVariable(tScript, "files", str.c_str())) {
			possibleValues.push_back(i);
		}
	}
	if (possibleValues.empty()) return 0;
	else return possibleValues[randfromInteger(0, int(possibleValues.size()) - 1)];
}

int getMugenDefDefaultPaletteNumber(MugenDefScript* tScript, int tRequested) {
	char defaults[200];
	getMugenDefStringOrDefault(defaults, tScript, "info", "pal.defaults", "");
	std::vector<int> order;
	for (const char* p = defaults; *p;) {
		char* end;
		const long value = strtol(p, &end, 10);
		if (end == p) {
			p++;
			continue;
		}
		if (value >= 1 && value <= 12) order.push_back(int(value));
		p = end;
	}
	if (tRequested < 1 || tRequested > int(order.size())) return tRequested;
	char name[20];
	sprintf(name, "pal%d", order[tRequested - 1]);
	if (!isMugenDefStringVariable(tScript, "files", name)) return tRequested;
	return order[tRequested - 1];
}

static int parsePlayerPreferredPalette(int tPalette, MugenDefScript* tScript, int tRootID) {
	if (tRootID >= 0 && tRootID < 2 && gPlayerDefinition.mSelectedPalette[tRootID]) {
		return gPlayerDefinition.mSelectedPalette[tRootID];
	}
	if (tPalette == -1) {
		return getPlayerRandomPaletteIndex(tScript);
	}
	else {
		return getMugenDefDefaultPaletteNumber(tScript, tPalette);
	}
}

static void loadPlayerFiles(char* tPath, DreamPlayer* tPlayer, MugenDefScript* tScript) {
	char file[200];
	char path[1024];
	char scriptPath[1024];
	char name[100];
	getPathToFile(path, tPath);

	getMugenDefStringOrDefault(file, tScript, "files", "cmd", "");
	assert(strcmp("", file));
	sprintf(scriptPath, "%s%s", path, file);
	// The .cmd and the .cns are read once each, for their commands or
	// constants and for their states (st is usually the .cns).
	LoadProfileStep cmdStep("cmd");
	MugenDefScript cmdScript;
	loadMugenDefScript(&cmdScript, scriptPath);
	tPlayer->mHeader->mFiles.mCommands = loadDreamMugenCommandsFromScript(&cmdScript);
	cmdStep.end();
	logMemoryState();
	tPlayer->mCommandID = registerDreamMugenCommands(tPlayer->mControllerID, &tPlayer->mHeader->mFiles.mCommands);
	logMemoryState();

	setDreamAssignmentCommandLookupID(tPlayer->mCommandID);
	getMugenDefStringOrDefault(file, tScript, "files", "cns", "");
	assert(strcmp("", file));
	sprintf(scriptPath, "%s%s", path, file);
	LoadProfileStep cnsStep("cns");
	char cnsPath[1024];
	strcpy(cnsPath, scriptPath);
	MugenDefScript cnsScript;
	loadMugenDefScript(&cnsScript, cnsPath);
	tPlayer->mHeader->mFiles.mConstants = loadDreamMugenConstantsFromScript(&cnsScript);
	cnsStep.end();
	tPlayer->mCustomSizeData = tPlayer->mHeader->mFiles.mConstants.mSizeData;
	logMemoryState();
	
	LoadProfileStep stcommonStep("stcommon");
	getMugenDefStringOrDefault(file, tScript, "files", "stcommon", "");
	sprintf(scriptPath, "%s%s", path, file);
	if (isFile(scriptPath)) {
		loadDreamMugenStateDefinitionsFromFile(&tPlayer->mHeader->mFiles.mConstants.mStates, scriptPath, 1);
	}
	else {
		sprintf(scriptPath, "%sdata/%s", getDolmexicaAssetFolder().c_str(), file);
		if (isFile(scriptPath)) {
			loadDreamMugenStateDefinitionsFromFile(&tPlayer->mHeader->mFiles.mConstants.mStates, scriptPath, 1);
		}
	}
	stcommonStep.end();
	logMemoryState();

	LoadProfileStep stStep("st");
	getMugenDefStringOrDefault(file, tScript, "files", "st", "");
	sprintf(scriptPath, "%s%s", path, file);
	std::string stPathLowercase = scriptPath, cnsPathLowercase = cnsPath;
	turnStringLowercase(stPathLowercase);
	turnStringLowercase(cnsPathLowercase);
	if (stPathLowercase == cnsPathLowercase) {
		loadDreamMugenStateDefinitionsFromScript(&tPlayer->mHeader->mFiles.mConstants.mStates, &cnsScript, scriptPath);
	}
	else if (isFile(scriptPath)) {
		loadDreamMugenStateDefinitionsFromFile(&tPlayer->mHeader->mFiles.mConstants.mStates, scriptPath);
	}
	unloadMugenDefScript(&cnsScript);
	stStep.end();
	logMemoryState();

	LoadProfileStep optionalStep("st1-st9");
	loadOptionalStateFiles(tScript, path, tPlayer);
	optionalStep.end();

	getMugenDefStringOrDefault(file, tScript, "files", "cmd", "");
	assert(strcmp("", file));
	sprintf(scriptPath, "%s%s", path, file);
	LoadProfileStep cmdStatesStep("cmd states");
	loadDreamMugenStateDefinitionsFromScript(&tPlayer->mHeader->mFiles.mConstants.mStates, &cmdScript, scriptPath);
	unloadMugenDefScript(&cmdScript);
	cmdStatesStep.end();

	resetDreamAssignmentCommandLookupID();

	getMugenDefStringOrDefault(file, tScript, "files", "anim", "");
	assert(strcmp("", file));
	sprintf(scriptPath, "%s%s", path, file);
	LoadProfileStep airStep("air");
	tPlayer->mHeader->mFiles.mAnimations = loadMugenAnimationFile(scriptPath);
	airStep.end();
	logMemoryState();

	char palettePath[1024];
	const auto preferredPalette = parsePlayerPreferredPalette(tPlayer->mPreferredPalette, tScript, tPlayer->mRootID);
	tPlayer->mPaletteNumber = preferredPalette;
	sprintf(name, "pal%d", preferredPalette);
	getMugenDefStringOrDefault(file, tScript, "files", name, "");
	int hasPalettePath = strcmp("", file);
	sprintf(palettePath, "%s%s", path, file);
	if(hasPalettePath && !isFile(palettePath)){
		logWarningFormat("Unable to find palette file %s. Ignoring.", palettePath);
		hasPalettePath = 0;
	}
	// The palette asked for missing (Harley Quinn has only pal1, Cammy no
	// pal3): one it has, the first of pal.defaults' then of pal1 to pal12,
	// as in MUGEN; not none (her first sprite shares it: a crash).
	if (!hasPalettePath) {
		std::vector<int> candidates;
		char defaults[200];
		getMugenDefStringOrDefault(defaults, tScript, "info", "pal.defaults", "");
		for (const char* q = defaults; *q;) {
			char* end;
			const long value = strtol(q, &end, 10);
			if (end == q) { q++; continue; }
			if (value >= 1 && value <= 12) candidates.push_back(int(value));
			q = end;
		}
		for (int i = 1; i <= 12; i++) candidates.push_back(i);
		for (const int candidate : candidates) {
			sprintf(name, "pal%d", candidate);
			getMugenDefStringOrDefault(file, tScript, "files", name, "");
			if (!strcmp("", file)) continue;
			sprintf(palettePath, "%s%s", path, file);
			if (!isFile(palettePath)) continue;
			hasPalettePath = 1;
			// PalNo the one asked for all the same (1 to 12), as MUGEN 1.1:
			// New Kyouki, with pal1 and pal2 only, has its 10P to 12P modes.
			if (preferredPalette < 1 || preferredPalette > 12) tPlayer->mPaletteNumber = candidate;
			break;
		}
	}
	getMugenDefStringOrDefault(file, tScript, "files", "sprite", "");
	assert(strcmp("", file));
	sprintf(scriptPath, "%s%s", path, file);

	tPlayer->mHeader->mFiles.mHasPalettePath = hasPalettePath;
	tPlayer->mHeader->mFiles.mPalettePath = copyToAllocatedString(palettePath);
	tPlayer->mHeader->mFiles.mSpritePath = copyToAllocatedString(scriptPath);

	getMugenDefStringOrDefault(file, tScript, "files", "sound", "");
	sprintf(scriptPath, "%s%s", path, file);
	LoadProfileStep sndStep("snd");
	if (isFile(scriptPath)) {
#ifdef __3DS__
		// [3DS] The first fighter's sounds take at most half of the linear
		// memory left for sounds, the other half the second's.
		setN3DSSoundFileShare(tPlayer->mRootID == 0 ? 0.5f : 1.0f);
#endif
		tPlayer->mHeader->mFiles.mSounds = loadMugenSoundFile(scriptPath);
	}
	else {
		tPlayer->mHeader->mFiles.mSounds = createEmptyMugenSoundFile();
	}
	sndStep.end();
	logMemoryState();

	setPlayerExternalDependencies(tPlayer);
	setHandledPhysicsUpdatedByOwner(tPlayer->mPhysicsElement, 1);

	if (getPlayerAILevel(tPlayer) || (getGameMode() == GAME_MODE_TRAINING && tPlayer->mRootID == 1)) {
		setDreamAIActive(tPlayer);
	}
}

static void initHitDefAttributeSlot(DreamHitDefAttributeSlot* tSlot) {
	tSlot->mIsActive = 0;
	tSlot->mNow = 0;
	tSlot->mTime = 0;
	tSlot->mIsHitBy = 0;
	tSlot->mFlag1.clear();
	tSlot->mFlag2.clear();
}

// The helpers and projectiles left, all gone at once: their own maps too.
static void clearPlayerHelperStore() {
	for (auto& entry : gPlayerDefinition.mHelperStore) delete_int_map(&entry.second.mProjectiles);
	gPlayerDefinition.mHelperStore.clear();
}

static void resetHelperState(DreamPlayer* p) {
	p->mFallDefenseMultiplier = 1;
	p->mCornerPushOffset = 0;
	p->mJuggleLeftByAttacker.clear();
	p->mJuggleChargedStateChange = -1;
	p->mHelpers = new_list();
	p->mProjectiles = new_int_map();

	p->mReceivedHitData.clear();
	p->mReceivedReversalDefPlayers.clear();
	p->mActiveTargets.clear();

	p->mNoWalkFlag = 0;
	p->mNoAutoTurnFlag = 0;
	p->mNoLandFlag = 0;
	p->mPushDisabledFlag = 0;
	p->mNoAirGuardFlag = 0;
	p->mNoCrouchGuardFlag = 0;
	p->mNoStandGuardFlag = 0;
	p->mNoKOSoundFlag = 0;
	p->mNoKOSlowdownFlag = 0;
	p->mUnguardableFlag = 0;
	p->mTransparencyFlag = 0;
	p->mWidthFlag = 0;
	p->mNoJuggleCheckFlag = 0;
	p->mDrawOffset = Vector3D(0, 0, 0);
	p->mJumpFlank = 0;
	p->mAirJumpCounter = 0;

	p->mIsHitOver = 1;
	p->mIsHitOverridden = 0;
	p->mIsFalling = 0;
	p->mCanRecoverFromFall = 0;

	p->mIsHitShakeActive = 0;
	p->mHitShakeNow = 0;
	p->mHitShakeDuration = 0;

	p->mIsHitOverWaitActive = 0;
	p->mHitOverNow = 0;
	p->mHitOverDuration = 0;

	p->mIsAngleActive = 0;
	p->mAngle = 0;
	p->mTempScale = Vector2D(1, 1);

	p->mCheeseWinFlag = 0;
	p->mSuicideWinFlag = 0;
	p->mPendingHitDamage = 0;
	p->mPendingHitDamageRootID = 0;
	p->mIsPendingHitDamageGuardKO = 0;

	p->mDefenseMultiplier = 1;
	p->mSuperDefenseMultiplier = 1;
	p->mFallDefenseMultiplier = 1;

	p->mIsFrozen = 0;

	p->mIsLyingDown = 0;
	p->mLyingDownTime = 0;
	p->mIsHitPaused = 0;
	p->mIsHitPauseOnlyShake = 0;
	p->mHitPauseNow = 0;
	p->mHitPauseDuration = 0;
	p->mHitPauseCountedGameTime = -1;
	p->mMoveContactCounter = 0;

	p->mSuperMoveTime = 0;
	p->mPauseMoveTime = 0;

	p->mHitCount = 0;
	p->mFallAmountInCombo = 0;
	p->mGetHitVarHitCount = 0;
	p->mGetHitVarGuarded = 0;
	p->mUnhittableTime = 0;
	p->mIsTakingGuardKOHit = 0;
	p->mGetHitVarAnimType = 0;
	p->mGetHitVarHitTime = -1;
	p->mGetHitVarCtrlTime = 0;
	p->mGetHitVarSlideTime = 0;
	p->mHitDefContacts.clear();

	p->mAttackMultiplier = 1;

	initPlayerHitData(p);
	initPlayerAfterImage(p);

	p->mFaceDirection = FACE_DIRECTION_RIGHT;

	p->mMoveReversed = 0;
	p->mMoveHit = 0;
	p->mWereMoveCountersJustSet = 0;
	p->mMoveGuarded = 0;
	p->mLastHitGuarded = 0;

	p->mHasLastContactProjectile = 0;

	p->mRoundsExisted = 0;

	p->mIsBound = 0;
	p->mBoundNow = 0;
	p->mBoundDuration = 0;
	p->mBoundFaceSet = 0;
	p->mBoundOffsetCameraSpace = Position2D(0, 0);
	p->mBoundPositionType = PLAYER_BIND_POSITION_TYPE_AXIS;
	p->mBoundTarget = NULL;
	p->mBoundID = 0;
	p->mBoundHelpers = new_list();

	p->mIsGuardingInternally = 0;

	p->mIsBeingJuggled = 0;
	p->mAirJugglePoints = 0;
	p->mJuggleLeftByAttacker.clear();
	p->mJuggleChargedStateChange = -1;
	p->mRecoverTime = 0;
	p->mRecoverTimeSinceHitPause = 0;
	p->mComboCounter = 0;
	p->mDisplayedComboCounter = 0;
	p->mIsDestroyed = 0;

	p->mHasOwnPalette = 1;

	int i;
	for (i = 0; i < 2; i++) {
		initHitDefAttributeSlot(&p->mNotHitBy[i]);
		p->mDustClouds[i].mLastDustTime = 0;
	}
}

static void loadPlayerState(DreamPlayer* p) {
	memset(p->mVars, 0, sizeof p->mVars);
	memset(p->mSystemVars, 0, sizeof p->mSystemVars);
	memset(p->mFloatVars, 0, sizeof p->mFloatVars);
	memset(p->mSystemFloatVars, 0, sizeof p->mSystemFloatVars);
	
	p->mID = 0;

	p->mIsInControl = 1;
	p->mIsAlive = 1;
	p->mRoundsWon = 0;

	resetHelperState(p);
	p->mIsHelper = 0;
	p->mParent = getPlayerRoot(p);
	p->mHelperIDInParent = -1;
	p->mHelperIDInRoot = -1;
	p->mHelperIDInStore = -1;

	p->mIsProjectile = 0;
	p->mProjectileID = -1;
	p->mProjectileDataID = -1;

	p->mPower = 0; 
	
	p->mIsBoundToScreenForever = 1;
	p->mIsBoundToScreenForTick = 1;
	p->mIsCameraFollowing = Vector3DI(1, 1, 1);

	p->mTimeDilatationNow = 0.0;
	p->mTimeDilatation = 1.0;
	p->mTimeDilatationUpdates = 1;
}

static void loadPlayerStateWithConstantsLoaded(DreamPlayer* p) {
	p->mHeader->mFiles.mConstants.mHeader.mLife = (int)(p->mHeader->mFiles.mConstants.mHeader.mLife * getLifeStartPercentage());
	p->mLife = (int)(p->mHeader->mFiles.mConstants.mHeader.mLife * p->mStartLifePercentage);
	p->mAirJugglePoints = p->mHeader->mFiles.mConstants.mHeader.mAirJugglePoints;
	setPlayerDrawOffsetX(p, 0, getPlayerCoordinateP(p));
	setPlayerDrawOffsetY(p, 0, getPlayerCoordinateP(p));
	setPlayerHitDataCoordinateP(p);

	if (doesDreamPlayerStartFacingLeft(p->mRootID)) {
		setPlayerFaceDirection(p, FACE_DIRECTION_LEFT);
	}
	else {
		setPlayerFaceDirection(p, FACE_DIRECTION_RIGHT);
	}
}

static void loadPlayerShadow(DreamPlayer* p) {
	const auto pos = getDreamStageCoordinateSystemOffset(getDreamMugenStageHandlerCameraCoordinateP()).xyz(SHADOW_Z);
	p->mShadow.mShadowPosition = *getHandledPhysicsPositionReference(p->mPhysicsElement);
	p->mShadow.mShadowPosition.y += getPlayerShadowOffset(p, getDreamMugenStageHandlerCameraCoordinateP());
	p->mShadow.mAnimationElement = addMugenAnimation(getMugenAnimation(&p->mHeader->mFiles.mAnimations, getMugenAnimationAnimationNumber(p->mAnimationElement)), gPlayerDefinition.mIsLoading ? NULL : &p->mHeader->mFiles.mSprites, pos);
	setMugenAnimationBasePosition(p->mShadow.mAnimationElement, &p->mShadow.mShadowPosition);
	setMugenAnimationCameraPositionReference(p->mShadow.mAnimationElement, getDreamMugenStageHandlerCameraPositionReference());
	setMugenAnimationDrawScale(p->mShadow.mAnimationElement, Vector2D(1, -getDreamStageShadowScaleY()) * p->mHeader->mFiles.mConstants.mSizeData.mScale * getPlayerToCameraScale(p));
	setMugenAnimationCameraEffectPositionReference(p->mShadow.mAnimationElement, getDreamMugenStageHandlerCameraEffectPositionReference());
	setMugenAnimationCameraScaleReference(p->mShadow.mAnimationElement, getDreamMugenStageHandlerCameraZoomReference());
	Vector3D color = getDreamStageShadowColor();
	if (isOnDreamcast()) {
		setMugenAnimationColor(p->mShadow.mAnimationElement, 0, 0, 0);
	}
	else {
		setMugenAnimationColorSolid(p->mShadow.mAnimationElement, color.x, color.y, color.z);
	}
	setMugenAnimationTransparency(p->mShadow.mAnimationElement, getDreamStageShadowTransparency() * isDrawingShadowsConfig());
	setMugenAnimationFaceDirection(p->mShadow.mAnimationElement, getMugenAnimationIsFacingRight(p->mAnimationElement));
}

static void loadPlayerReflection(DreamPlayer* p) {
	const auto pos = getDreamStageCoordinateSystemOffset(getDreamMugenStageHandlerCameraCoordinateP()).xyz(REFLECTION_Z);
	p->mReflection.mPosition = *getHandledPhysicsPositionReference(p->mPhysicsElement);
	p->mReflection.mAnimationElement = addMugenAnimation(getMugenAnimation(&p->mHeader->mFiles.mAnimations, getMugenAnimationAnimationNumber(p->mAnimationElement)), gPlayerDefinition.mIsLoading ? NULL : &p->mHeader->mFiles.mSprites, pos);

	setMugenAnimationBasePosition(p->mReflection.mAnimationElement, &p->mReflection.mPosition);
	setMugenAnimationCameraPositionReference(p->mReflection.mAnimationElement, getDreamMugenStageHandlerCameraPositionReference());
	setMugenAnimationDrawScale(p->mReflection.mAnimationElement, Vector2D(1, -1) * p->mHeader->mFiles.mConstants.mSizeData.mScale * getPlayerToCameraScale(p));
	setMugenAnimationCameraEffectPositionReference(p->mReflection.mAnimationElement, getDreamMugenStageHandlerCameraEffectPositionReference());
	setMugenAnimationCameraScaleReference(p->mReflection.mAnimationElement, getDreamMugenStageHandlerCameraZoomReference());
	setMugenAnimationBlendType(p->mReflection.mAnimationElement, BLEND_TYPE_ADDITION);
	setMugenAnimationTransparency(p->mReflection.mAnimationElement, getDreamStageReflectionTransparency());
	setMugenAnimationFaceDirection(p->mReflection.mAnimationElement, getMugenAnimationIsFacingRight(p->mAnimationElement));
}

static void loadPlayerDebug(DreamPlayer* p) {
	setMugenAnimationCollisionDebug(p->mAnimationElement, gPlayerDefinition.mIsCollisionDebugActive);

	char text[2];
	text[0] = '\0';
	p->mDebug.mCollisionTextID = addMugenText(text, Vector3D(0, 0, 1), -1);
	setMugenTextAlignment(p->mDebug.mCollisionTextID, MUGEN_TEXT_ALIGNMENT_CENTER);
}

static void loadSinglePlayerFromMugenDefinition(DreamPlayer* p)
{
	beginCompatSection(p->mHeader->mFiles.mDefinitionPath);
	const uint64_t compatStart = getLoadProfileTicks();
	const int compatHeapStart = getCompatHeapUsedKB();

	MugenDefScript script; 
	loadMugenDefScript(&script, p->mHeader->mFiles.mDefinitionPath);

	loadPlayerState(p);
	loadPlayerHeaderFromScript(p->mHeader, &script);
	loadPlayerFiles(p->mHeader->mFiles.mDefinitionPath, p, &script);
	loadPlayerShadow(p);
	loadPlayerReflection(p);
	loadPlayerStateWithConstantsLoaded(p);
	loadPlayerDebug(p);

	addCompatLine("P%d %s: mugenversion %s, localcoord %dx%d, files %.0f ms, heap +%d KB, %d states",
		p->mRootID + 1, p->mHeader->mConstants.mName, p->mHeader->mConstants.mMugenVersion, p->mHeader->mConstants.mLocalCoordinates.x, p->mHeader->mConstants.mLocalCoordinates.y,
		getLoadProfileMilliseconds(getLoadProfileTicks() - compatStart), getCompatHeapUsedKB() - compatHeapStart, (int)p->mHeader->mFiles.mConstants.mStates.mStates.size());
	unloadMugenDefScript(&script);
	endCompatSection();
}

// MUGEN's player IDs (the ID trigger, PlayerID): the two players from
// HelperMax (56) on, then each helper made the next one, started again for
// each match and not each round (see Ikemen's initPlayerID). The helper's
// own id (Helper, IsHelper, NumHelper) is mID. The ID trigger gave that id,
// 0 for both players, and PlayerID looked only among one's own helpers:
// PlayerID(an ID kept of the enemy) was the player itself.
static const int MUGEN_FIRST_PLAYER_ID = 56;

static void resetPlayerUniqueIDs() {
	gPlayerDefinition.mPlayers[0].mUniqueID = MUGEN_FIRST_PLAYER_ID;
	gPlayerDefinition.mPlayers[1].mUniqueID = MUGEN_FIRST_PLAYER_ID + 1;
	gPlayerDefinition.mUniqueIDCounter = MUGEN_FIRST_PLAYER_ID + 1;
}

void loadPlayers(MemoryStack* tMemoryStack) {
	setProfilingSectionMarkerCurrentFunction();

	gPlayerDefinition.mIsLoading = 1;

	clearPlayerHelperStore();
	gPlayerDefinition.mAllPlayers = new_list();
	gPlayerDefinition.mAllProjectiles.clear();
	list_push_back(&gPlayerDefinition.mAllPlayers, &gPlayerDefinition.mPlayers[0]);
	list_push_back(&gPlayerDefinition.mAllPlayers, &gPlayerDefinition.mPlayers[1]);

	gPlayerDefinition.mMemoryStack = tMemoryStack;
	int i = 0;
	for (i = 0; i < 2; i++) {
		gPlayerDefinition.mPlayers[i].mHeader = &gPlayerDefinition.mPlayerHeader[i];
		gPlayerDefinition.mPlayers[i].mRoot = &gPlayerDefinition.mPlayers[i];
		gPlayerDefinition.mPlayers[i].mOtherPlayer = &gPlayerDefinition.mPlayers[i ^ 1];
		gPlayerDefinition.mPlayers[i].mRootID = i;
		gPlayerDefinition.mPlayers[i].mControllerID = i;
		loadSinglePlayerFromMugenDefinition(&gPlayerDefinition.mPlayers[i]);
	}

	resetPlayerUniqueIDs();

	gPlayerDefinition.mIsLoading = 0;
	gPlayerDefinition.mHasLoadedSprites = 0;
}

#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
// [3DS] High resolution characters (drawn smaller than their sprites: Chun
// Li HD's [Size] scale .25, her 1280x960 sprites four times MUGEN's) are
// read smaller, as high resolution stages are, and drawn back at their
// size. At most at MUGEN's own resolution (a texel for each of its 320
// pixels across, as the other characters; nearer than that the GPU's
// nearest texel would skip some, no sharper); further when both fighters'
// true color sprites (kept as they are, never let go) would not fit in the
// texture memory left: Chun Li HD at a quarter took 29 MB, against herself
// 59 of the 52 there are (both screens and the sprites drawn over each
// other then, see prism's 3ds/linearguard_3ds.cpp), a fifth 39.
static float getN3DSPlayerDrawnScale(DreamPlayer* tPlayer) {
	const auto& scale = tPlayer->mHeader->mFiles.mConstants.mSizeData.mScale;
	return std::min(scale.x, scale.y) * 320.0f / std::max(1, getPlayerCoordinateP(tPlayer));
}

static int getN3DSPlayerNaturalDownscale(DreamPlayer* tPlayer) {
	const float drawnScale = getN3DSPlayerDrawnScale(tPlayer);
	return (drawnScale > 0 && drawnScale * 1.25f < 0.5f) ? std::max(1, int(1.0f / drawnScale + 0.5f)) : 1;
}

// Texture memory left after both fighters' true color sprites: the
// paletted ones (made again when drawn), the effects, the fight's own.
static const long long N3DS_PLAYER_TEXTURE_HEADROOM = 10 * 1024 * 1024;
static const int N3DS_PLAYER_MAXIMUM_DOWNSCALE = 8;
// Its sprites no longer than MUGEN's screen (320) on either side read whole:
// those drawn at their own size, not at the character's (Art the Clown's
// blood and hit sparks, 30 to 264 pixels across, read four times smaller as
// his 1176x764 ones were drawn in big blocks); all read smaller if those do
// not fit either.
static const int N3DS_PLAYER_WHOLE_SIDE = 320;
static int gN3DSPlayerDownscales[2] = { 1, 1 };
static int gN3DSPlayerWholeSide = N3DS_PLAYER_WHOLE_SIDE;
static long long gN3DSPlayerTrueColorBytes[2] = { -1, -1 };   // -1: not estimated

// [3DS] The fighters' sprite files together, in bytes (from their .defs:
// known before anything of theirs is loaded, the stage first).
size_t getN3DSFightersSpriteFileBytes() {
	size_t ret = 0;
	for (int i = 0; i < 2; i++) {
		char defPath[1024], folder[1024], sprite[1024];
		getPlayerDefinitionPath(defPath, i);
		if (!*defPath || !isFile(defPath)) continue;
		MugenDefScript script;
		loadMugenDefScript(&script, defPath);
		getMugenDefStringOrDefault(sprite, &script, "files", "sprite", "");
		unloadMugenDefScript(&script);
		if (!*sprite) continue;
		getPathToFile(folder, defPath);
		std::string path = std::string(folder) + sprite;
		for (auto& c : path) if (c == '\\') c = '/';
		if (isFile(path)) ret += size_t(getFileSize(path.c_str()));
	}
	return ret;
}

// A fight of two big fighters (65 MB of sprite files for Abyss and
// Onslaught: their sprites, the stage's and the heap not all fitting).
static const size_t N3DS_HEAVY_FIGHT_SPRITE_BYTES = 48 * 1024 * 1024;

int isN3DSHeavyFight() {
	return getN3DSFightersSpriteFileBytes() >= N3DS_HEAVY_FIGHT_SPRITE_BYTES;
}

static void chooseN3DSPlayerDownscales() {
	int natural[2];
	for (int i = 0; i < 2; i++) {
		natural[i] = getN3DSPlayerNaturalDownscale(&gPlayerDefinition.mPlayers[i]);
		gN3DSPlayerDownscales[i] = natural[i];
		gN3DSPlayerTrueColorBytes[i] = -1;
	}
	gN3DSPlayerWholeSide = N3DS_PLAYER_WHOLE_SIDE;
#ifndef __3DS__
	if (getenv("N3DS_SIM_WHOLE_SIDE")) gN3DSPlayerWholeSide = atoi(getenv("N3DS_SIM_WHOLE_SIDE"));
#endif
	if (natural[0] == 1 && natural[1] == 1) return;
	const long long budget = (long long)linearSpaceFree() - N3DS_PLAYER_TEXTURE_HEADROOM;
	long long total = 0;
	for (int wholeSide : { gN3DSPlayerWholeSide, 0 }) {
		gN3DSPlayerWholeSide = wholeSide;
		int isAtMost = 1;
		for (int extra = 0; ; extra++) {
			isAtMost = 1;
			total = 0;
			for (int i = 0; i < 2; i++) {
				// Only the high resolution ones read smaller still.
				const int factor = natural[i] > 1 ? std::min(natural[i] + extra, N3DS_PLAYER_MAXIMUM_DOWNSCALE) : 1;
				if (natural[i] > 1 && factor < N3DS_PLAYER_MAXIMUM_DOWNSCALE) isAtMost = 0;
				gN3DSPlayerDownscales[i] = factor;
				const long long bytes = estimateMugenSpriteFileTrueColorTextureBytes(gPlayerDefinition.mPlayers[i].mHeader->mFiles.mSpritePath, factor, wholeSide);
				gN3DSPlayerTrueColorBytes[i] = bytes;
				if (bytes > 0) total += bytes;
			}
			if (total <= budget || isAtMost) break;
		}
		if (total <= budget) break;
	}
	addLoadProfileLine("  fighters' sprites read %d and %d times smaller (up to %d pixels whole): %lld KB of true color textures, %lld KB there", gN3DSPlayerDownscales[0], gN3DSPlayerDownscales[1], gN3DSPlayerWholeSide, total / 1024, budget / 1024);
#ifndef __3DS__
	fprintf(stderr, "fighters' sprites read %d and %d times smaller: %lld KB of true color textures, %lld KB there\n", gN3DSPlayerDownscales[0], gN3DSPlayerDownscales[1], total / 1024, budget / 1024);
#endif
	addCompatLine("fighters' sprites read %d and %d times smaller (%lld KB of true color textures for %lld KB)", gN3DSPlayerDownscales[0], gN3DSPlayerDownscales[1], total / 1024, budget / 1024);
}
#endif

static void loadSinglePlayerSprites(DreamPlayer* tPlayer) {
	beginCompatSection(tPlayer->mHeader->mFiles.mDefinitionPath);
	const uint64_t compatStart = getLoadProfileTicks();
	const int compatTextureStart = getCompatTextureFreeKB();
	setMugenSpriteFileReaderToUsePalette(tPlayer->mRootID);
#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
	// [3DS] The heap left when sprites do not fit (those are streamed): 7 MB
	// for the fight (helpers, explods, the streamed sprites read when
	// drawn; with 6, New Kyouki's fight reached 45 of the 48 MB and the
	// next one ran out); for the first player, also about the other's
	// sprites (one and a half times their file: with about their file,
	// 2002 Rugal after New Kyouki had none left, all read when drawn), at
	// most half of what is free.
	size_t heapReserve = 7 * 1024 * 1024;
	if (tPlayer->mRootID == 0) {
		const size_t otherSize = (size_t)getFileSize(gPlayerDefinition.mPlayers[1].mHeader->mFiles.mSpritePath);
		const size_t heapUsed = mallinfo().uordblks;
		const size_t heapFree = __ctru_heap_size > heapUsed ? __ctru_heap_size - heapUsed : 0;
		heapReserve += std::min(otherSize + otherSize / 2, heapFree / 2);
	}
	setMugenSpriteFileReaderHeapReserve(heapReserve);
#endif
#ifdef __3DS__
	// The texture memory too: the first fighter's textures made at load
	// take at most half of what is free, the second its share; with a high
	// resolution one, what is left but the second's true color sprites
	// (estimated from its sprite list) and some room.
	if (tPlayer->mRootID == 0) chooseN3DSPlayerDownscales();
	if (tPlayer->mRootID == 0 && gN3DSPlayerTrueColorBytes[1] >= 0) setN3DSTextureLoadReserve(size_t(gN3DSPlayerTrueColorBytes[1] + N3DS_PLAYER_TEXTURE_HEADROOM));
	else setN3DSTextureLoadReserve(tPlayer->mRootID == 0 ? linearSpaceFree() / 2 : 0);
#endif
#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
#ifndef __3DS__
	if (tPlayer->mRootID == 0) chooseN3DSPlayerDownscales();
#endif
	{
		const int downscale = gN3DSPlayerDownscales[tPlayer->mRootID];
		setMugenSpriteFileReaderDownscale(downscale);
		setMugenSpriteFileReaderKeepingSmallSpritesWhole(gN3DSPlayerWholeSide);
		if (downscale > 1) logFormat("P%d sprites read %d times smaller (drawn at %.2f of their size)", tPlayer->mRootID + 1, downscale, getN3DSPlayerDrawnScale(tPlayer));
	}
#endif
	tPlayer->mHeader->mFiles.mSprites = loadMugenSpriteFile(tPlayer->mHeader->mFiles.mSpritePath, tPlayer->mHeader->mFiles.mHasPalettePath, tPlayer->mHeader->mFiles.mPalettePath);
	// Its color with no palette file: an SFF v2's palette 1,palno for 1,1, as
	// MUGEN 1.1 (Baiken, Mr. Satan); nothing if it has none such.
	if (!tPlayer->mHeader->mFiles.mHasPalettePath && tPlayer->mPaletteNumber > 1 && tPlayer->mPaletteNumber <= 12) {
		remapMugenSpriteFilePalette(&tPlayer->mHeader->mFiles.mSprites, Vector2DI(1, 1), Vector2DI(1, tPlayer->mPaletteNumber), tPlayer->mRootID);
	}
#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
	setMugenSpriteFileReaderDownscale(1);
	setMugenSpriteFileReaderKeepingSmallSpritesWhole(0);
#endif
	setMugenSpriteFileReaderToNotUsePalette();
#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
	setMugenSpriteFileReaderHeapReserve(4 * 1024 * 1024);
#endif
#ifdef __3DS__
	setN3DSTextureLoadReserve(0);
#endif
	addCompatLine("P%d sprites %s: %d, %.0f ms, textures %d KB",
		tPlayer->mRootID + 1, tPlayer->mHeader->mFiles.mSpritePath, (int)tPlayer->mHeader->mFiles.mSprites.mAllSprites.size(),
		getLoadProfileMilliseconds(getLoadProfileTicks() - compatStart), compatTextureStart - getCompatTextureFreeKB());
	endCompatSection();
	logMemoryState();

	setMugenAnimationSprites(tPlayer->mAnimationElement, &tPlayer->mHeader->mFiles.mSprites);
	setMugenAnimationSprites(tPlayer->mShadow.mAnimationElement, &tPlayer->mHeader->mFiles.mSprites);
	setMugenAnimationSprites(tPlayer->mReflection.mAnimationElement, &tPlayer->mHeader->mFiles.mSprites);
}

void loadPlayerSprites() {
	int i;
	for (i = 0; i < 2; i++) {
		loadSinglePlayerSprites(&gPlayerDefinition.mPlayers[i]);
	}

	gPlayerDefinition.mHasLoadedSprites = 1;
}

static void unloadHelperStateWithoutFreeingOwnedHelpersAndProjectile(DreamPlayer* p) {
	// projectiles shouldn't have helpers, so no need to move them
	delete_list(&p->mHelpers);
	delete_int_map(&p->mProjectiles);
	p->mReceivedHitData.clear();
	p->mReceivedReversalDefPlayers.clear();
	p->mActiveTargets.clear();

	delete_list(&p->mBoundHelpers);
}

static void unloadPlayerState(DreamPlayer* p) {
	p->mReceivedHitData.clear();
	p->mReceivedReversalDefPlayers.clear();
	p->mActiveTargets.clear();
	clearPlayerHitData(p);
	removePlayerAfterImage(p);
}

static void unloadPlayerFiles(DreamPlayerHeader* tHeader) {
	unloadDreamMugenConstantsFile(&tHeader->mFiles.mConstants);
	unloadDreamMugenCommandFile(&tHeader->mFiles.mCommands);
	unloadMugenAnimationFile(&tHeader->mFiles.mAnimations);
	unloadMugenSpriteFile(&tHeader->mFiles.mSprites);
	unloadMugenSoundFile(&tHeader->mFiles.mSounds);
}

static void unloadSinglePlayer(DreamPlayer* p, DreamPlayerHeader* tHeader) {
	unloadPlayerState(p);
	unloadPlayerFiles(tHeader);
}

static void unloadPlayerHeader(int i) {
	gPlayerDefinition.mPlayerHeader[i].mFiles.mConstants.mStates.mStates = std::map<int, DreamMugenState>();

	gPlayerDefinition.mPlayerHeader[i].mCustomOverrides.mHasCustomDisplayName = 0;
}

void unloadPlayers() {
	setProfilingSectionMarkerCurrentFunction();

	int i;
	for (i = 0; i < 2; i++) {
		unloadPlayerHeader(i);
		unloadSinglePlayer(&gPlayerDefinition.mPlayers[i], &gPlayerDefinition.mPlayerHeader[i]);
	}
	destroyAllDreamTriggerPrograms();

	clearPlayerHelperStore();
	gPlayerDefinition.mAllProjectiles.clear();
}

static void removeSingleHelperCB(void* /*tCaller*/, void* tData) {
	DreamPlayer* p = (DreamPlayer*)tData;
	list_map(&p->mHelpers, removeSingleHelperCB, NULL);
	destroyPlayer(p);
}

static void removePlayerHelpers(DreamPlayer* p) {
	list_map(&p->mHelpers, removeSingleHelperCB, NULL);
}

void removeProjectile(DreamPlayer* p);

static void collectSingleProjectileCB(void* tCaller, void* tData) {
	((std::vector<DreamPlayer*>*)tCaller)->push_back((DreamPlayer*)tData);
}

// Its projectiles too, when a round or the fight starts over: New Kyouki's
// "babies" (projectiles made when he loses) stayed on the stage after a
// restart.
static void removePlayerProjectiles(DreamPlayer* p) {
	std::vector<DreamPlayer*> projectiles;
	int_map_map(&p->mProjectiles, collectSingleProjectileCB, &projectiles);
	for (const auto projectile : projectiles) {
		if (stl_set_contains(gPlayerDefinition.mAllProjectiles, projectile)) removeProjectile(projectile);
	}
}

static void resetPlayerVariables(DreamPlayer* p) {
	for (int i = 0; i < getPlayerDataIntPersistIndex(p); i++) {
		setPlayerVariable(p, i, 0);
	}

	for (int i = 0; i < getPlayerDataFloatPersistIndex(p); i++) {
		setPlayerFloatVariable(p, i, 0);
	}
}

static void forceUnpausePlayer(DreamPlayer* p);
static void removePlayerBindingInternal(DreamPlayer* tPlayer);

// What a round's start clears, as in MUGEN 1.1 (Ikemen's clearState and
// prepareNextRound): the multipliers set by AttackMulSet and DefenceMulSet
// (in MUGEN a round-1 AttackMulSet 3 no longer counts in round 2; here the
// round-2 hit did 86 instead of 57), targets, binds, the active HitDef,
// the get-hit and move-hit state, PalFX, AfterImage and system variables.
static void resetPlayerRoundSystemState(DreamPlayer* p) {
	p->mPendingHitDamage = 0;
	p->mIsPendingHitDamageGuardKO = 0;
	p->mAttackMultiplier = 1;
	p->mDefenseMultiplier = 1;
	p->mSuperDefenseMultiplier = 1;
	p->mFallDefenseMultiplier = 1;

	dropPlayerTargets(p, -1, 0);
	removePlayerBindingInternal(p);
	setHitDataInactive(p);

	p->mIsHitOver = 1;
	p->mIsHitOverridden = 0;
	p->mIsFalling = 0;
	p->mCanRecoverFromFall = 0;
	p->mIsHitShakeActive = 0;
	p->mHitShakeNow = 0;
	p->mHitShakeDuration = 0;
	p->mIsHitOverWaitActive = 0;
	p->mHitOverNow = 0;
	p->mHitOverDuration = 0;
	p->mIsLyingDown = 0;
	p->mLyingDownTime = 0;
	p->mHitCount = 0;
	p->mFallAmountInCombo = 0;
	p->mGetHitVarHitCount = 0;
	p->mGetHitVarGuarded = 0;
	p->mUnhittableTime = 0;
	p->mIsTakingGuardKOHit = 0;
	p->mGetHitVarAnimType = 0;
	p->mGetHitVarHitTime = -1;
	p->mGetHitVarCtrlTime = 0;
	p->mGetHitVarSlideTime = 0;
	p->mHitDefContacts.clear();
	p->mIsBeingJuggled = 0;
	p->mAirJugglePoints = p->mHeader->mFiles.mConstants.mHeader.mAirJugglePoints;
	p->mJuggleLeftByAttacker.clear();
	p->mJuggleChargedStateChange = -1;
	p->mRecoverTime = 0;
	p->mRecoverTimeSinceHitPause = 0;
	p->mIsGuardingInternally = 0;

	p->mMoveReversed = 0;
	p->mMoveHit = 0;
	p->mMoveGuarded = 0;
	p->mMoveContactCounter = 0;
	p->mWereMoveCountersJustSet = 0;
	p->mLastHitGuarded = 0;
	p->mHasLastContactProjectile = 0;

	p->mIsAngleActive = 0;
	p->mAngle = 0;
	p->mTempScale = Vector2D(1, 1);

	removeMugenAnimationPaletteEffectIfExists(p->mAnimationElement);
	removePlayerAfterImage(p);
	initPlayerAfterImage(p);

	// The system variables too (Ikemen's sysVarRangeSet over all of them).
	memset(p->mSystemVars, 0, sizeof p->mSystemVars);
	memset(p->mSystemFloatVars, 0, sizeof p->mSystemFloatVars);
}

static void resetSinglePlayer(DreamPlayer* p) {
	p->mIsAlive = 1;

	p->mLife = (int)(p->mHeader->mFiles.mConstants.mHeader.mLife * p->mStartLifePercentage);
	setDreamLifeBarPercentage(p, p->mStartLifePercentage);

	forceUnpausePlayer(p);
	resetPlayerPosition(p);

	if (doesDreamPlayerStartFacingLeft(p->mRootID)) {
		setPlayerFaceDirection(p, FACE_DIRECTION_LEFT);
	}
	else {
		setPlayerFaceDirection(p, FACE_DIRECTION_RIGHT);
	}

	removePlayerHelpers(p);
	removePlayerProjectiles(p);
	resetPlayerVariables(p);
	// Its NotHitBy, HitBy and HitOverride let go, as MUGEN (Ikemen's
	// clearState at each round's start): Abyss's win pose (180) sets
	// NotHitBy SCA for good (time -1); kept, nothing hit him in the next
	// round (Onslaught's second form's attacks all went through him).
	for (int i = 0; i < 2; i++) initHitDefAttributeSlot(&p->mNotHitBy[i]);
	clearPlayerHitOverrides(p);
	p->mCornerPushOffset = 0;
	resetDreamRegisteredStateMachineControllerPersistence(p->mRegisteredStateMachine);
	resetPlayerRoundSystemState(p);
}

void resetPlayers()
{
	resetSinglePlayer(&gPlayerDefinition.mPlayers[0]);
	resetSinglePlayer(&gPlayerDefinition.mPlayers[1]);
	removeAllExplods();
}

static void resetSinglePlayerEntirely(DreamPlayer* p) {
	p->mRoundsWon = 0;
	p->mRoundsExisted = 0;
	p->mPower = 0;
	setDreamPowerBarPercentage(p, 0, p->mPower);
}

void resetPlayersEntirely()
{
	resetPlayers();
	resetSinglePlayerEntirely(&gPlayerDefinition.mPlayers[0]);
	resetSinglePlayerEntirely(&gPlayerDefinition.mPlayers[1]);
	resetPlayerUniqueIDs();
}

void resetPlayerPosition(DreamPlayer* p)
{
	setPlayerPosition(p, getDreamPlayerStartingPositionInCameraCoordinates(p->mRootID), getDreamMugenStageHandlerCameraCoordinateP());
}

static int isPlayerGuarding(DreamPlayer* p);

// The engine's own moves from the inputs (walk, jump, crouch, stand up)
// wait for the -3, -2 and -1 states, which may change state instead; the
// first one asked for in a tick is the one (jumping before crouching before
// walking, as in MUGEN).
static void changePlayerStateHardcoded(DreamPlayer* p, int tState) {
	if (hasDreamHandledStateMachineHardcodedState(p->mRegisteredStateMachine)) return;
	setDreamHandledStateMachineHardcodedState(p->mRegisteredStateMachine, tState);
}

// Walking as in MUGEN (see Ikemen's actionPrepare): forward or back, not
// both, and back not within guard distance (it guards there) unless
// standing guard was off; braking from 20 back to 0 needs no control and
// comes with both or neither held. NoWalk keeps it from starting only.
static void updateWalking(DreamPlayer* p) {
	if (p->mIsHelper) return;
	const int isWalkPrevented = p->mNoWalkFlag;
	p->mNoWalkFlag = 0;

	const int isHoldingForward = isPlayerCommandActive(p, "holdfwd");
	const int isHoldingBack = isPlayerCommandActive(p, "holdback");
	if (getPlayerState(p) == 20 && isHoldingForward == isHoldingBack) {
		changePlayerStateHardcoded(p, 0);
		return;
	}

	if (isWalkPrevented) return;
	if (!p->mIsInControl) return;
	if (isPlayerGuarding(p)) return;
	if (getPlayerStateType(p) != MUGEN_STATE_TYPE_STANDING) return;

	const int isBackCounted = isHoldingBack && (!isPlayerInGuardDistance(p) || p->mPreviousNoStandGuardFlag);
	if (isHoldingForward != isBackCounted && getPlayerState(p) != 20) {
		changePlayerStateHardcoded(p, 20);
	}
}

static void updateAirJumping(DreamPlayer* p) {
	if (p->mIsHelper) return;
	if (!p->mIsInControl) return;
	if (getPlayerStateType(p) != MUGEN_STATE_TYPE_AIR) return;

	int hasJumpLeft = p->mAirJumpCounter < p->mHeader->mFiles.mConstants.mMovementData.mAllowedAirJumpAmount;
	int hasMinimumHeight = -getPlayerPositionY(p, getPlayerCoordinateP(p)) >= p->mHeader->mFiles.mConstants.mMovementData.mAirJumpMinimumHeight;

	if (isPlayerCommandActive(p, "holdup") && p->mJumpFlank && hasJumpLeft && hasMinimumHeight) {
		p->mJumpFlank = 0;
		p->mAirJumpCounter++;
		changePlayerStateHardcoded(p, 45);
	}
}

static void updateJumpFlank(DreamPlayer* p) {
	if (p->mJumpFlank) return;
	p->mJumpFlank |= !isPlayerCommandActive(p, "holdup");
}

static void updateJumping(DreamPlayer* p) {
	if (p->mIsHelper) return;
	if (!p->mIsInControl) return;
	if (getPlayerStateType(p) != MUGEN_STATE_TYPE_STANDING) return;


	if (isPlayerCommandActive(p, "holdup") && getPlayerState(p) != 40) {
		changePlayerStateHardcoded(p, 40);
	}
}

static void updateLanding(DreamPlayer* p) {
	if (p->mIsHelper) return;
	if (p->mNoLandFlag) {
		p->mNoLandFlag = 0;
		return;
	}

	Position pos = *getHandledPhysicsPositionReference(p->mPhysicsElement);
	if (getPlayerPhysics(p) != MUGEN_STATE_PHYSICS_AIR) return;
	if (isPlayerPaused(p)) return;


	Velocity vel = *getHandledPhysicsVelocityReference(p->mPhysicsElement);
	if (pos.y >= 0 && vel.y >= 0) {
		setPlayerControl(p, 1);
		changePlayerState(p, 52);
	}
}

static void updateCrouchingDown(DreamPlayer* p) {
	if (p->mIsHelper) return;
	if (!p->mIsInControl) return;
	if (getPlayerStateType(p) != MUGEN_STATE_TYPE_STANDING) return;


	if (isPlayerCommandActive(p, "holddown") && getPlayerState(p) != 10) {
		changePlayerStateHardcoded(p, 10);
	}
}

static void updateStandingUp(DreamPlayer* p) {
	if (p->mIsHelper) return;
	if (!p->mIsInControl) return;
	if (getPlayerStateType(p) != MUGEN_STATE_TYPE_CROUCHING) return;


	if (!isPlayerCommandActive(p, "holddown") && getPlayerState(p) != 12) {
		changePlayerStateHardcoded(p, 12);
	}
}

static void setPlayerFaceDirection(DreamPlayer* p, FaceDirection tDirection) {
	if (p->mFaceDirection == tDirection) return;

	setMugenAnimationFaceDirection(p->mAnimationElement, tDirection == FACE_DIRECTION_RIGHT);
	setMugenAnimationFaceDirection(p->mShadow.mAnimationElement, getMugenAnimationIsFacingRight(p->mAnimationElement));
	setMugenAnimationFaceDirection(p->mReflection.mAnimationElement, getMugenAnimationIsFacingRight(p->mAnimationElement));

	if (!p->mIsHelper) {
		setDreamMugenCommandFaceDirection(p->mCommandID, tDirection);
	}

	p->mFaceDirection = tDirection;
}

// Turning to face the other player as MUGEN (and Ikemen) do it: the root
// alone, with its turning animation (5 standing, 6 crouching).
static void autoTurnPlayer(DreamPlayer* p) {
	DreamPlayer* p2 = getPlayerOtherPlayer(p);
	const float x1 = getHandledPhysicsPositionReference(p->mPhysicsElement)->x;
	const float x2 = getHandledPhysicsPositionReference(p2->mPhysicsElement)->x;
	const int isFacingRight = getPlayerIsFacingRight(p);
	const float distX = isFacingRight ? x2 - x1 : x1 - x2;
	if (distX >= 0) return;
	const auto type = getPlayerStateType(p);
	const int turnAnimation = type == MUGEN_STATE_TYPE_STANDING ? 5 : (type == MUGEN_STATE_TYPE_CROUCHING ? 6 : -1);
	if (turnAnimation >= 0 && getPlayerAnimationNumber(p) != turnAnimation && hasMugenAnimation(&p->mHeader->mFiles.mAnimations, turnAnimation)) {
		changePlayerAnimation(p, turnAnimation);
	}
	setPlayerFaceDirection(p, isFacingRight ? FACE_DIRECTION_LEFT : FACE_DIRECTION_RIGHT);
}

// Each tick only in states 0, 11, 20 and 52 (at its animation's end), with
// control or once the round is over, as in MUGEN: in any state with control
// Apocalypse turned in his own standing state when jumped over, his body's
// parts mirrored around him.
static void updateAutoTurn(DreamPlayer* p) {
	if (p->mNoAutoTurnFlag) {
		p->mNoAutoTurnFlag = 0;
		return;
	}
	if (p->mIsHelper) return;
	if (!p->mIsInControl && getDreamRoundStateNumber() <= 2) return;

	const int state = getPlayerState(p);
	const int isTurningState = state == 0 || state == 11 || state == 20 || (state == 52 && !getPlayerAnimationTimeDeltaUntilFinished(p));
	if (!isTurningState) return;

	autoTurnPlayer(p);
}

// And when a state change starts with control, standing or crouching, while
// the round is on (MUGEN's own, see Ikemen's changeStateEx).
void autoTurnPlayerOnStateChange(DreamPlayer* p)
{
	if (p->mIsHelper || p->mIsProjectile || p->mNoAutoTurnFlag) return;
	if (!p->mIsInControl || getDreamRoundStateNumber() > 2) return;
	const auto type = getPlayerStateType(p);
	if (type != MUGEN_STATE_TYPE_STANDING && type != MUGEN_STATE_TYPE_CROUCHING) return;
	autoTurnPlayer(p);
}

// One whose physics is not run after its states (see updatePlayerPhysicsAfterStates).
static void updatePositionFreeze(DreamPlayer* p) {
	if (p->mIsFrozen) {
		Position* pos = getHandledPhysicsPositionReference(p->mPhysicsElement);
		*pos = p->mFreezePosition;
		p->mIsFrozen = 0;
	}
}

static void updateGettingUp(DreamPlayer* p) {
	if (p->mIsHelper) return;
	if (getPlayerState(p) != 5110 && !p->mIsLyingDown) return;

	if (!p->mIsLyingDown) {
		increasePlayerFallAmountInCombo(p);
		p->mLyingDownTime = 0;
		p->mIsLyingDown = 1;
		return;
	}

	if (p->mIsLyingDown && getPlayerState(p) != 5110) {
		// Hit while lying down (5080, 5081: still on the ground): the time
		// lying down goes on from where it was, as in MUGEN and Ikemen, not
		// from 0 again (Modern Kitana's stomp kept the other down for good).
		if (getPlayerStateType(p) == MUGEN_STATE_TYPE_LYING) return;
		p->mIsLyingDown = 0;
		return;
	}

	p->mLyingDownTime++;
	if (hasPressedAnyButtonFlankSingle(p->mRootID)) p->mLyingDownTime++;
	if (p->mLyingDownTime >= p->mHeader->mFiles.mConstants.mHeader.mLiedownTime) {
		p->mIsLyingDown = 0;
		changePlayerState(p, 5120);
	}

}

static void updateFall(DreamPlayer* p) {
	if (p->mIsHelper) return;
	if (!p->mIsFalling) return;

	if (!p->mIsHitPaused) {
		p->mRecoverTimeSinceHitPause++;
	}
}

// MoveContact, MoveHit, MoveGuarded and MoveReversed count up from 1, a
// tick at a time out of the hitpause; as in MUGEN (Ikemen's mctime, raised
// after the states run) the states see 1 on the tick after the contact.
// The hits are found before this, in the same tick: raised at once, an
// attacker without a hitpause (pausetime = 0) saw 2 at once and never 1
// (Apocalypse's missiles go off on "MoveContact = 1": they hit and stayed
// on, more each super, until the round was over).
static void updateHitPause(DreamPlayer* p) {
	const int wereMoveCountersJustSet = p->mWereMoveCountersJustSet;
	p->mWereMoveCountersJustSet = 0;
	if (!p->mIsHitPaused) {
		if (wereMoveCountersJustSet) return;
		if (p->mMoveHit) p->mMoveHit++;
		if (p->mMoveGuarded) p->mMoveGuarded++;
		if (p->mMoveReversed) p->mMoveReversed++;
		if (p->mMoveContactCounter) p->mMoveContactCounter++;
		return;
	}
	
	if (p->mHitPauseCountedGameTime == getDreamGameTime()) return;
	p->mHitPauseNow++;
	if (p->mHitPauseNow >= p->mHitPauseDuration) {
		setPlayerUnHitPaused(p);
	}
}

static void updateBindingPosition(DreamPlayer* p) {
	DreamPlayer* bindRoot = p->mBoundTarget;
	auto pos = getPlayerPosition(bindRoot, getDreamMugenStageHandlerCameraCoordinateP());

	if (p->mBoundPositionType == PLAYER_BIND_POSITION_TYPE_HEAD) {
		pos = pos + getPlayerHeadPosition(bindRoot, getDreamMugenStageHandlerCameraCoordinateP());
	}
	else if (p->mBoundPositionType == PLAYER_BIND_POSITION_TYPE_MID) {
		pos = pos + getPlayerMiddlePosition(bindRoot, getDreamMugenStageHandlerCameraCoordinateP());
	}

	if (getPlayerIsFacingRight(bindRoot)) {
		pos = pos + p->mBoundOffsetCameraSpace;
	}
	else {
		pos = pos + Vector2D(-p->mBoundOffsetCameraSpace.x, p->mBoundOffsetCameraSpace.y);
	}

	setPlayerPosition(p, pos, getDreamMugenStageHandlerCameraCoordinateP());

	if (p->mBoundFaceSet) {
		if (p->mBoundFaceSet == 1) setPlayerIsFacingRight(p, getPlayerIsFacingRight(bindRoot));
		else setPlayerIsFacingRight(p, !getPlayerIsFacingRight(bindRoot));
	}
}

static void removePlayerBindingInternal(DreamPlayer* tPlayer) {
	if (!tPlayer->mIsBound) return;
	tPlayer->mIsBound = 0;

	DreamPlayer* boundTo = tPlayer->mBoundTarget;
	if (!isPlayer(boundTo)) return;
	list_remove(&boundTo->mBoundHelpers, tPlayer->mBoundID);
}

static void updateBinding(DreamPlayer* p) {
	if (!p->mIsBound) return;
	// Held by another's TargetBind, as in MUGEN (see Ikemen's update): it
	// falls on its own (state 5050) when the one holding it is gone or is
	// being hit, and the hold's time runs while that one is not paused.
	if (p->mIsBoundByTargetBind) {
		DreamPlayer* holder = p->mBoundTarget;
		if (!isPlayer(holder) || holder->mIsDestroyed || getPlayerStateMoveType(holder) == MUGEN_STATE_MOVE_TYPE_BEING_HIT) {
			removePlayerBindingInternal(p);
			changePlayerStateToSelf(p, 5050);
			return;
		}
		if (isPlayerPaused(holder)) {
			updateBindingPosition(p);
			return;
		}
	}
	else if (isPlayerPaused(p)) return;

	p->mBoundNow++;
	// Time -1 binds for good, as in MUGEN: it was let go at once (Onslaught's
	// head, bound to his body with time -1, left behind as he moved).
	if (!isPlayer(p->mBoundTarget) || (p->mBoundDuration >= 0 && p->mBoundNow >= p->mBoundDuration)) {
		removePlayerBindingInternal(p);
		return;
	}

	updateBindingPosition(p);
}

static int isPlayerGuarding(DreamPlayer* p) {
	if (p->mIsTakingGuardKOHit) return 0;
	return getPlayerState(p) >= 120 && getPlayerState(p) <= 155;
}


static int doesFlagPreventGuarding(DreamPlayer* p) {
	if (getPlayerStateType(p) == MUGEN_STATE_TYPE_STANDING && p->mNoStandGuardFlag) return 1;
	if (getPlayerStateType(p) == MUGEN_STATE_TYPE_CROUCHING && p->mNoCrouchGuardFlag) return 1;
	if (getPlayerStateType(p) == MUGEN_STATE_TYPE_AIR && p->mNoAirGuardFlag) return 1;

	return 0;
}

static void setPlayerGuarding(DreamPlayer* p) {
	p->mIsGuardingInternally = 1;
	changePlayerState(p, 120);
}

static void setPlayerUnguarding(DreamPlayer* p) {
	p->mIsGuardingInternally = 0;

	if (getPlayerStateType(p) == MUGEN_STATE_TYPE_STANDING) {
		changePlayerState(p, 0);
	}
	else if (getPlayerStateType(p) == MUGEN_STATE_TYPE_CROUCHING) {
		changePlayerState(p, 11);
	}
	else if (getPlayerStateType(p) == MUGEN_STATE_TYPE_AIR) {
		changePlayerState(p, 51);
	}
	else {
		logWarningFormat("Unknown player state %d. Defaulting to state 0.", getPlayerStateType(p));
		changePlayerState(p, 0);
	}
}

static void updateGuarding(DreamPlayer* p) {
	if (p->mIsHelper) return;
	if (isPlayerPaused(p)) return;
	if (!p->mIsInControl) return;
	if (isPlayerGuarding(p)) {
		return;
	}
	if (doesFlagPreventGuarding(p)) return;

	if (isPlayerCommandActive(p, "holdback") && isPlayerBeingAttacked(p) && isPlayerInGuardDistance(p)) {
		setPlayerGuarding(p);
	}
}

static void updateGuardingOver(DreamPlayer* p) {
	if (p->mIsHelper) return;
	if (isPlayerPaused(p)) return;
	if (!p->mIsInControl) return;
	if (getPlayerState(p) != 140) return;
	if (getPlayerAnimationTimeDeltaUntilFinished(p)) return;

	setPlayerUnguarding(p);
}

static int isPlayerGuardingInternally(DreamPlayer* p) {
	return p->mIsGuardingInternally;
}

static void updateGuardingFlags(DreamPlayer* p) {
	// Out of the guard states another way (New Kyouki's walk into his state
	// 100001): no longer guarding. Left set, the "guard not allowed" below
	// later sent him to state 0 without control, frozen for good.
	if (isPlayerGuardingInternally(p) && !isPlayerGuarding(p)) p->mIsGuardingInternally = 0;
	if (isPlayerGuardingInternally(p) && doesFlagPreventGuarding(p)) {
		setPlayerUnguarding(p);
	}

	p->mNoAirGuardFlag = 0;
	p->mNoCrouchGuardFlag = 0;
	p->mPreviousNoStandGuardFlag = p->mNoStandGuardFlag;
	p->mNoStandGuardFlag = 0;
	p->mUnguardableFlag = 0;
}

static int updateSinglePlayer(DreamPlayer* p);
static void setPlayerDead(DreamPlayer* p);
static int isDreamKOPossible();

static int updateSinglePlayerCB(void* tCaller, void* tData) {
	(void)tCaller;
	DreamPlayer* p = (DreamPlayer*)tData;
	return updateSinglePlayer(p);
}

static void updateSingleHitAttributeSlot(DreamHitDefAttributeSlot* tSlot) {
	if (!tSlot->mIsActive) return;
	// A negative time never runs out, as in MUGEN and Ikemen (Abyss's
	// "No Push" helper, NotHitBy SCA with time = -1, was thrown by Jason
	// and then stood up as a copy of Abyss).
	if (tSlot->mTime < 0) return;

	tSlot->mNow++;
	if (tSlot->mNow >= tSlot->mTime) {
		tSlot->mIsActive = 0;
	}
}

// The defense going up each time the player hits the ground in a fall
// (fall.defence_up, in states 5070 and 5100), back to normal once out of
// the hit, as in MUGEN and Ikemen: juggles with knockdowns took their full
// damage every time.
static void updateFallDefense(DreamPlayer* p) {
	if (isPlayerPaused(p)) return;
	if (getPlayerStateMoveType(p) != MUGEN_STATE_MOVE_TYPE_BEING_HIT) {
		p->mFallDefenseMultiplier = 1;
		return;
	}
	const int state = getPlayerState(p);
	if ((state == 5070 || state == 5100) && getPlayerTimeInState(p) == 1) {
		p->mFallDefenseMultiplier *= (p->mHeader->mFiles.mConstants.mHeader.mFallDefenseUp + 100) / 100.0f;
	}
}

static void updateHitAttributeSlots(DreamPlayer* p) {
	if (isPlayerPaused(p)) return;

	int i;
	for (i = 0; i < 2; i++) {
		updateSingleHitAttributeSlot(&p->mNotHitBy[i]);
	}
}

// The NotHitBy and HitBy times count down right before the player's states
// run (not in a tick its states do not), as in MUGEN and Ikemen: one of time
// 1, set by a state every tick, is on for the hits until it runs again.
// Apocalypse's body, NotHitBy SCA each tick, was hit (when it had run its
// states early, guarding) and knocked down, left lying for good.
void updatePlayerHitByTimesBeforeStates(DreamPlayer* p)
{
	updateHitAttributeSlots(p);
}

static void updateProjectileTimeSinceContact(DreamPlayer* p) {
	if (!p->mHasLastContactProjectile) return;

	p->mLastContactProjectileTime++;
}

// The juggle points against each attacker let go once no longer being hit
// (or once KOed down), as MUGEN removes it from the attackers' targets.
static void updatePlayerAirJuggle(DreamPlayer* p) {
	if (p->mJuggleLeftByAttacker.empty()) return;
	if (getPlayerStateMoveType(p) == MUGEN_STATE_MOVE_TYPE_BEING_HIT && getPlayerState(p) != 5150) return;
	p->mJuggleLeftByAttacker.clear();
}

// Where an animation's boxes are now: its position reference is set only
// when drawn (a frame late, and never in the tests that do not draw).
static Vector2D getAnimationBoxesPosition(MugenAnimationHandlerElement* e) {
	const Position pos = e->mHasBasePositionReference ? *e->mBasePositionReference + e->mOffset : e->mOffset;
	return pos.xy();
}

// The Clsn2 boxes of the animations' current steps, where hits are looked
// for: whether one of each player's touches one of the other's.
static int havePlayersPassiveBoxesOverlap(DreamPlayer* p, DreamPlayer* tOther) {
	MugenAnimationHandlerElement* e1 = p->mAnimationElement;
	MugenAnimationHandlerElement* e2 = tOther->mAnimationElement;
	CollisionListData* list1 = getDreamPlayerPassiveCollisionList(p);
	CollisionListData* list2 = getDreamPlayerPassiveCollisionList(tOther);
	const Vector2D pos1 = getAnimationBoxesPosition(e1);
	const Vector2D pos2 = getAnimationBoxesPosition(e2);
	for (const auto& box1 : e1->mActiveHitboxes) {
		if (box1.mList != list1 || box1.mCollider.mType != COLLISION_RECT) continue;
		CollisionRect r1 = box1.mCollider.mImpl.mRect;
		r1.mTopLeft = r1.mTopLeft + pos1;
		r1.mBottomRight = r1.mBottomRight + pos1;
		for (const auto& box2 : e2->mActiveHitboxes) {
			if (box2.mList != list2 || box2.mCollider.mType != COLLISION_RECT) continue;
			CollisionRect r2 = box2.mCollider.mImpl.mRect;
			r2.mTopLeft = r2.mTopLeft + pos2;
			r2.mBottomRight = r2.mBottomRight + pos2;
			if (checkCollision(r1, r2)) return 1;
		}
	}
	return 0;
}

// Pushing as in MUGEN (see Ikemen's pushDetection): their sizes overlap in
// height too, each one's height up from its own feet, and their Clsn2 boxes
// touch. Only the other one bound to the player (a throw) stops it, not the
// player's own bound helpers: Apocalypse (height 300, his parts bound to him)
// was jumped over, then turned with his parts not, and came apart.
static void updateCornerPush(DreamPlayer* p);

// A player with PlayerPush 0 still pushes the other one when that one has
// it: as in MUGEN 1.1 (traced), the other moves away by half the overlap
// each tick while it does not move; only with both at 0 do they pass
// through each other. Onslaught (PlayerPush 0 in his -2) did not move his
// opponent; his Sentinel Force (3200) then hit him at the wrong times.
static void updatePush(DreamPlayer* p) {
	if (isPlayerPaused(p)) return;
	if (isPlayerHelper(p)) return;
	if (p->mIsBound) return;

	DreamPlayer* otherPlayer = getPlayerOtherPlayer(p);
	if (otherPlayer->mIsBound) return;
	if (p->mPushDisabledFlag && otherPlayer->mPushDisabledFlag) return;
	// Only one of them pushing: done once, from the one that does not.
	if (!p->mPushDisabledFlag && otherPlayer->mPushDisabledFlag) return;
	const int isMovingSelf = !p->mPushDisabledFlag;

	const int coordinateP = getPlayerCoordinateP(p);
	const float x1 = getPlayerPositionX(p, coordinateP);
	const float x2 = getPlayerPositionX(otherPlayer, coordinateP);

	const float y1 = getPlayerPositionY(p, coordinateP);
	const float y2 = getPlayerPositionY(otherPlayer, coordinateP);
	if (y1 - getPlayerHeight(p, coordinateP) >= y2) return;
	if (y2 - getPlayerHeight(otherPlayer, coordinateP) >= y1) return;
	if (!havePlayersPassiveBoxesOverlap(p, otherPlayer)) return;

	// Pushed apart by how much their widths overlap, whichever way each
	// faces (as Ikemen's size boxes). By their fronts alone, one behind the
	// other facing the same way (hit from behind, it keeps facing away for
	// some ticks) was never pushed: they stood one inside the other.
	const float front1 = getPlayerFrontXPlayer(p, coordinateP);
	const float back1 = getPlayerBackXPlayer(p, coordinateP);
	const float front2 = getPlayerFrontXPlayer(otherPlayer, coordinateP);
	const float back2 = getPlayerBackXPlayer(otherPlayer, coordinateP);
	const float overlap = std::min(std::max(front1, back1), std::max(front2, back2)) - std::max(std::min(front1, back1), std::min(front2, back2));
	if (overlap <= 0) return;

	const float direction = x1 < x2 ? -1.0f : 1.0f;
	if (isMovingSelf) setPlayerPositionX(p, x1 + direction * overlap / 2, coordinateP);
	setPlayerPositionX(otherPlayer, x2 - direction * overlap / 2, coordinateP);
}

static void updateAngle(DreamPlayer* p) {
	if (p->mIsAngleActive) {
		setMugenAnimationDrawAngle(p->mAnimationElement, degreesToRadians(p->mAngle));
		p->mIsAngleActive = 0;
	}
	else {
		setMugenAnimationDrawAngle(p->mAnimationElement, 0);
	}
}

static void updateScale(DreamPlayer* p) {
	const auto drawScale = Vector2D(getPlayerScaleX(p), getPlayerScaleY(p)) * p->mTempScale * getPlayerToCameraScale(p);
	setMugenAnimationDrawScale(p->mAnimationElement, drawScale);
	setMugenAnimationDrawScale(p->mShadow.mAnimationElement, Vector2D(1, -getDreamStageShadowScaleY()) * drawScale);
	setMugenAnimationDrawScale(p->mReflection.mAnimationElement, Vector2D(1, -1) * drawScale);
	p->mTempScale = Vector2D(1, 1);
}

static void updatePushFlags() {
	getRootPlayer(0)->mPushDisabledFlag = 0;
	getRootPlayer(1)->mPushDisabledFlag = 0;
}

#define CORNER_CHECK_EPSILON 1

// At the screen's side, by its edges as bound there (a Width of this
// tick's) or by its position alone, as Ikemen: Chun Li xi's guard sets a
// Width's edges some ticks; by them alone she was not in the corner while
// she stood at the wall, no corner push for the one hitting her, Scream's
// blocked chain went on forever.
static int isPlayerInCornerWithEdges(DreamPlayer* p, int tIsCheckingRightCorner, float tBack, float tFront) {
	if (tIsCheckingRightCorner) {
		float right = getDreamStageRightOfPlayfield(getPlayerCoordinateP(p)) - getDreamStageRightEdgeMinimumPlayerDistance(getPlayerCoordinateP(p));
		float maxX = max(tBack, tFront);
		return (maxX > right - CORNER_CHECK_EPSILON);
	}
	else {
		float left = getDreamStageLeftOfPlayfield(getPlayerCoordinateP(p)) + getDreamStageLeftEdgeMinimumPlayerDistance(getPlayerCoordinateP(p));
		float minX = min(tBack, tFront);
		return (minX < left + CORNER_CHECK_EPSILON);
	}
}

static int isPlayerInCorner(DreamPlayer* p, int tIsCheckingRightCorner) {
	const int coordinateP = getPlayerCoordinateP(p);
	if (isPlayerInCornerWithEdges(p, tIsCheckingRightCorner, getPlayerBackXStage(p, coordinateP), getPlayerFrontXStage(p, coordinateP))) return 1;
	const float x = getPlayerPositionX(p, coordinateP);
	return isPlayerInCornerWithEdges(p, tIsCheckingRightCorner, x, x);
}

static void updateStageBorderPost(DreamPlayer* p) {
	if (!p->mIsBoundToScreenForTick || !p->mIsBoundToScreenForever) return;
	// Bound to the other player (held or holding on), it may leave the
	// screen, as in MUGEN: its binding comes after the screen's bounds.
	if (!p->mIsHelper && p->mIsBound) return;

	// As far as the stage's screenleft and screenright from the screen's
	// sides (15 in most stages): the sprites, wider than the players' bodies,
	// were cut at the sides.
	float left = getDreamStageLeftOfPlayfield(getPlayerCoordinateP(p)) + getDreamStageLeftEdgeMinimumPlayerDistance(getPlayerCoordinateP(p));
	float right = getDreamStageRightOfPlayfield(getPlayerCoordinateP(p)) - getDreamStageRightEdgeMinimumPlayerDistance(getPlayerCoordinateP(p));

	float back = getPlayerBackXStage(p, getPlayerCoordinateP(p));
	float front = getPlayerFrontXStage(p, getPlayerCoordinateP(p));
	float minX = min(back, front);
	float maxX = max(back, front);

	float x = getPlayerPositionX(p, getPlayerCoordinateP(p));

	if (minX < left) {
		x += left - minX;
		setPlayerPositionX(p, x, getPlayerCoordinateP(p));
	}
	else if (maxX > right) {
		x -= maxX - right;
		setPlayerPositionX(p, x, getPlayerCoordinateP(p));
	}
}

static void updatePlayerReceivedHits(DreamPlayer* p);
static void setPlayerAttackerHitPaused(DreamPlayer* p, int tDuration);

static void updateStageBorderPre(DreamPlayer* p) {
	if (!p->mIsBoundToScreenForTick || !p->mIsBoundToScreenForever) {
		p->mIsBoundToScreenForTick = 1;
		return;
	}

	updateStageBorderPost(p);
}

static void updateKOFlags(DreamPlayer* p) {
	p->mNoKOSoundFlag = 0;
	p->mNoKOSlowdownFlag = 0;
}

static void updateTransparencyFlag(DreamPlayer* p) {
	if (!p->mTransparencyFlag) return;

	setMugenAnimationBlendType(p->mAnimationElement, BLEND_TYPE_NORMAL);
	setMugenAnimationTransparency(p->mAnimationElement, 1);
	setMugenAnimationDestinationTransparency(p->mAnimationElement, 1);

	p->mTransparencyFlag = 0;
}

static void updateShadow(DreamPlayer* p) {
	if (!isDrawingShadowsConfig()) return;

	p->mShadow.mShadowPosition = *getHandledPhysicsPositionReference(p->mPhysicsElement);
	p->mShadow.mShadowPosition.y *= -getDreamStageShadowScaleY();
	p->mShadow.mShadowPosition.y += getPlayerShadowOffset(p, getDreamMugenStageHandlerCameraCoordinateP());
	
	const auto posY = -std::abs(getDreamScreenHeight(getPlayerCoordinateP(p))-getPlayerScreenPositionY(p, getPlayerCoordinateP(p)));
	const auto t = getDreamStageShadowFadeRangeFactor(posY, getPlayerCoordinateP(p));
	setMugenAnimationTransparency(p->mShadow.mAnimationElement, t*getDreamStageShadowTransparency());
}

static void updateReflection(DreamPlayer* p) {
	p->mReflection.mPosition = *getHandledPhysicsPositionReference(p->mPhysicsElement);
	if (!p->mInvisibilityFlag) {
		setMugenAnimationVisibility(p->mReflection.mAnimationElement, p->mReflection.mPosition.y <= 0);
	}
	p->mReflection.mPosition.y *= -1;

}

// A character or helper moves right after running its states, as in
// MUGEN (and Ikemen), not with everything else at the start of the next
// tick: a helper reading where its parent is then sees where he went this
// tick. New Kyouki pulls himself back to his hit-taking helper if more than
// 5 pixels apart, the helper following him: moved later, every dash of his
// (30 pixels a tick into a grab) was pulled back to where he started.
static void applyPlayerPendingHitDamage(DreamPlayer* p);

void updatePlayerPhysicsAfterStates(DreamPlayer* p)
{
	if (!isPlayer(p) || isPlayerDestroyed(p) || isPlayerProjectile(p)) return;
	applyPlayerPendingHitDamage(p);
	if (!p->mPhysicsElement->mIsUpdatedByOwner) return;
	// PosFreeze: its velocity does not move it this tick, as in MUGEN (and
	// Ikemen's posUpdate); what its states set (PosSet, PosAdd) stays, as
	// does a PosFreeze from the state it left this tick (common1's 5100 into
	// 5101: Kung Fu Man bounced a tick early, from 3 pixels further).
	if (p->mIsFrozen) {
		Position* pos = getHandledPhysicsPositionReference(p->mPhysicsElement);
		const Position before = *pos;
		updateHandledPhysicsNow(p->mPhysicsElement);
		*pos = before;
		p->mIsFrozen = 0;
		return;
	}
	updateHandledPhysicsNow(p->mPhysicsElement);
}

static void updatePlayerPhysicsClamp(DreamPlayer* p) {
	auto vel = getHandledPhysicsVelocityReference(p->mPhysicsElement);
	if (!vel->x && !vel->y) return;
	// Standing physics stops a sliding character once under a pixel a tick
	// (in 320 wide coordinates), as MUGEN and Ikemen do.
	if (p->mStatePhysics == MUGEN_STATE_PHYSICS_STANDING && std::fabs(vel->x) < transformDreamCoordinates(1.0, 320, getPlayerCoordinateP(p))) vel->x = 0;
	const float PHYSICS_EPSILON = 1e-6f;
	if (std::fabs(vel->x) < PHYSICS_EPSILON) vel->x = 0;
	if (std::fabs(vel->y) < PHYSICS_EPSILON) vel->y = 0;
}

static void clearPlayerReceivedHits(DreamPlayer* p);

// The hits taken this tick by one that did not run (frozen in a Pause or
// SuperPause, or slowed down) wait for its next update: they were let go
// unseen.
static void clearPlayerReceivedHitsIfUpdated(DreamPlayer* p) {
	if (!p->mTimeDilatationUpdates) return;
	clearPlayerReceivedHits(p);
}

// The updates counted before: a projectile hit by another can be removed in
// it (its hit animation's end), and the loop read its count after (only
// with more than one update a frame, the game sped up).
static void updateSingleProjectilePreStateMachine(DreamPlayer* p) {
	p->mTimeDilatationNow += p->mTimeDilatation;
	p->mTimeDilatationUpdates = (int)p->mTimeDilatationNow;
	p->mTimeDilatationNow -= p->mTimeDilatationUpdates;
	const int updates = p->mTimeDilatationUpdates;
	for (int currentUpdate = 0; currentUpdate < updates; currentUpdate++) {
		if (!isValidPlayerOrProjectile(p)) break;
		updatePlayerReceivedHits(p);
	}
}

static void collectProjectileCB(void* tCaller, void* tData) {
	((std::vector<DreamPlayer*>*)tCaller)->push_back((DreamPlayer*)tData);
}

static void updateSingleProjectile(DreamPlayer* p) {
	for (int currentUpdate = 0; currentUpdate < p->mTimeDilatationUpdates; currentUpdate++) {
		updateShadow(p);
		updateReflection(p);
		updateScale(p);
		updateAfterImage(p);
		updatePlayerPhysicsClamp(p);
	}
	clearPlayerReceivedHitsIfUpdated(p);
}

static void updateSingleProjectileCB(void* tCaller, void* tData) {
	(void)tCaller;
	updateSingleProjectile((DreamPlayer*)tData);
}

// Training mode refills the characters themselves, not their helpers: a
// helper's life is its own business (New Kyouki sets his helper's to 0 so
// that it follows him, !Alive; refilled, it stayed put and so did he).
static void updatePlayerTrainingMode(DreamPlayer* p) {
	if (!gPlayerDefinition.mIsInTrainingMode) return;
	if (isPlayerHelper(p) || isPlayerProjectile(p)) return;
	if (!getPlayerControl(p)) return;

	addPlayerLife(p, p, 3);
	addPlayerPower(p, 50);
}

static void updatePlayerDebug(DreamPlayer* p) {
	if (!gPlayerDefinition.mIsCollisionDebugActive) return;

	float sx = getPlayerScreenPositionX(p, getDreamMugenStageHandlerCameraCoordinateP());
	float sy = getPlayerScreenPositionY(p, getDreamMugenStageHandlerCameraCoordinateP());

	Position pos = Vector3D(sx, sy+5, PLAYER_DEBUG_TEXT_Z);
	setMugenTextPosition(p->mDebug.mCollisionTextID, pos);

	char text[100];
	if (getPlayerStateMoveType(p) == MUGEN_STATE_MOVE_TYPE_ATTACK) {
		sprintf(text, "%s %d H", getPlayerDisplayName(p), getPlayerID(p));
	}
	else {
		sprintf(text, "%s %d", getPlayerDisplayName(p), getPlayerID(p));
	}

	changeMugenText(p->mDebug.mCollisionTextID, text);
}

static void updatePlayerDisplayedCombo(DreamPlayer* p) {
	DreamPlayer* otherPlayer = getPlayerOtherPlayer(p);

	if (getPlayerControl(otherPlayer)) {
		p->mDisplayedComboCounter = 0;
	}
}

static void updateActiveTargets(DreamPlayer* p) {
	if (getPlayerStateMoveType(p) != MUGEN_STATE_MOVE_TYPE_ATTACK && getPlayerControl(p)) {
		p->mActiveTargets.clear();
	}

	auto it = p->mActiveTargets.begin();
	while (it != p->mActiveTargets.end()) {
		auto current = it;
		it++;
		auto otherPlayer = current->second;
		if (!isPlayer(otherPlayer) || getPlayerStateMoveType(otherPlayer) != MUGEN_STATE_MOVE_TYPE_BEING_HIT || getPlayerControl(otherPlayer)) {
			p->mActiveTargets.erase(current);
		}
	}
}

static void updatePlayerHitOver(DreamPlayer* p) {
	if (!p->mIsHitOverWaitActive) return;

	p->mHitOverNow++;
	if (p->mHitOverNow >= p->mHitOverDuration) {
		setPlayerHitOver(p);
	}
}

// The shake ends as the attacker's hitpause does (both set as the hit is
// taken, before the states run): MUGEN's pausetime = 12,12 leaves the two
// frozen 12 ticks and the one hit in 5001 the tick the attacker moves again
// (Ikemen's hitshaketime, counted down after the states). Ended a tick
// later, the one hit got up a tick after MUGEN: a tick more to combo on.
static void updatePlayerHitShake(DreamPlayer* p) {
	if (!p->mIsHitShakeActive) return;

	p->mHitShakeNow++;
	if (p->mHitShakeNow >= p->mHitShakeDuration) {
		setPlayerHitShakeOver(p);
	}
}

static void setSinglePlayerSpeed(DreamPlayer* p, float tSpeed);

static int updatePlayerSuperPauseStopAndReturnIfStopped(DreamPlayer* p) {
	if(!isDreamSuperPauseActive()) return 0;

	const auto timeSinceSuperPauseStarted = getDreamSuperPauseTimeSinceStart();
	const auto owningPlayerMoveTime = (p == getDreamSuperPauseOwner()) ? getDreamSuperPauseMoveTime() : 0;
	const auto playerMoveTime = std::max(p->mSuperMoveTime, owningPlayerMoveTime);
	if (playerMoveTime <= timeSinceSuperPauseStarted) {
		setSinglePlayerSpeed(p, 0);
		return 1;
	}

	return 0;
}

static int updatePlayerPauseStopAndReturnIfStopped(DreamPlayer* p) {
	if (!isDreamPauseActive() || isDreamSuperPauseActive()) return 0;

	const auto timeSincePauseStarted = getDreamPauseTimeSinceStart();
	const auto owningPlayerMoveTime = (p == getDreamPauseOwner()) ? getDreamPauseMoveTime() : 0;
	const auto playerMoveTime = std::max(p->mPauseMoveTime, owningPlayerMoveTime);
	if (playerMoveTime <= timeSincePauseStarted) {
		setSinglePlayerSpeed(p, 0);
		return 1;
	}

	return 0;
}

static void removeDestroyedPlayerReferencesFromSinglePlayer(DreamPlayer* tPlayer, DreamPlayer* tDestroyedPlayer) {
	if (tPlayer == tDestroyedPlayer) return;

	tPlayer->mReceivedReversalDefPlayers.erase(tDestroyedPlayer);
	// The hit got from a helper now gone (a fan, blood): its root stands in
	// for it (GetHitVar(HitShakeTime) read the freed helper, Modern Kitana).
	if (tPlayer->mActiveHitData.mPlayer == tDestroyedPlayer) tPlayer->mActiveHitData.mPlayer = tDestroyedPlayer->mRoot;
	// A projectile of a helper now gone: its root's from now on (Onslaught's
	// helpers fire and go; the hit then wrote into the freed helper, and the
	// 3DS heap was broken).
	if (tPlayer->mIsProjectile && tPlayer->mParent == tDestroyedPlayer) tPlayer->mParent = tDestroyedPlayer->mRoot;

	auto it = tPlayer->mActiveTargets.begin();
	while (it != tPlayer->mActiveTargets.end()) {
		auto current = it;
		it++;
		if (current->second == tDestroyedPlayer) tPlayer->mActiveTargets.erase(current);
	}
}

static void removeDestroyedPlayerReferencesCB(void* tCaller, void* tData) {
	removeDestroyedPlayerReferencesFromSinglePlayer((DreamPlayer*)tData, (DreamPlayer*)tCaller);
}

static void removeDestroyedPlayerReferencesProjectileCB(DreamPlayer* tDestroyedPlayer, DreamPlayer* tData) {
	removeDestroyedPlayerReferencesFromSinglePlayer(tData, tDestroyedPlayer);
}

static void removeDestroyedPlayerReferences(DreamPlayer* p) {
	list_map(&gPlayerDefinition.mAllPlayers, removeDestroyedPlayerReferencesCB, p);
	stl_set_map(gPlayerDefinition.mAllProjectiles, removeDestroyedPlayerReferencesProjectileCB, p);
}

static void updatePlayerDestruction(DreamPlayer* p) {
	removeDestroyedPlayerReferences(p);
	if (gPlayerDefinition.mHelperStore.find(p->mHelperIDInStore) == gPlayerDefinition.mHelperStore.end()) {
		logErrorFormat("Unable to delete helper %d %d, unable to find id %d in store. Ignoring.", p->mRootID, p->mID, p->mHelperIDInStore);
		return;
	}
	removeDreamRegisteredStateMachine(p->mRegisteredStateMachine);
	// A helper's own (empty) projectile map, made when it was: kept, it was
	// lost with each helper (New Kyouki remakes his hit-taking one at every
	// hit: some 3 MB in half a minute against Abyss, and the heap ran out).
	// A projectile's was let go already.
	if (!isPlayerProjectile(p)) delete_int_map(&p->mProjectiles);
	gPlayerDefinition.mHelperStore.erase(p->mHelperIDInStore);
}

static int updateSinglePlayer(DreamPlayer* p) {
	for (int currentUpdate = 0; currentUpdate < p->mTimeDilatationUpdates; currentUpdate++) {
		if (p->mIsDestroyed) {
			updatePlayerDestruction(p);

			return 1;
		}
		if (!p->mIsHelper && !p->mIsProjectile && p->mIsAlive && p->mLife <= 0 && !isDreamNoKOActive() && isDreamKOPossible()) setPlayerDead(p);

		if (updatePlayerSuperPauseStopAndReturnIfStopped(p)) break;
		if (updatePlayerPauseStopAndReturnIfStopped(p)) break;
		updateLanding(p);
		updateFallDefense(p);
		updateProjectileTimeSinceContact(p);
		updateGuarding(p);
		updateGuardingOver(p);
		updateGuardingFlags(p);
		updatePlayerAirJuggle(p);
		updatePlayerDisplayedCombo(p);
		updatePush(p);
		updateCornerPush(p);
		updateStageBorderPost(p);
		updateKOFlags(p);
		updateShadow(p);
		updateReflection(p);
		updateAfterImage(p);
		updateAngle(p);
		updateScale(p);
		updatePlayerPhysicsClamp(p);
		updateActiveTargets(p);
		updatePlayerTrainingMode(p);
		updatePlayerDebug(p);
		updateAutoTurn(p);
	}
	clearPlayerReceivedHitsIfUpdated(p);

	list_remove_predicate(&p->mHelpers, updateSinglePlayerCB, NULL);
	int_map_map(&p->mProjectiles, updateSingleProjectileCB, NULL);
	return 0;
}

void updatePlayers()
{
	setProfilingSectionMarkerCurrentFunction();
	int i;
	for (i = 0; i < 2; i++) {
		updateSinglePlayer(&gPlayerDefinition.mPlayers[i]);
	}
}

static void updatePlayersWithCaller(void* /*tCaller*/) {
	setProfilingSectionMarkerCurrentFunction();

	updatePlayers();
}

// The hits it took last tick came before a TargetState it was put in this
// tick (in MUGEN hits are taken at the end of a tick, here at the start of
// the next one): taken first, the TargetState then still holds. New
// Kyouki's 12100 puts his opponent in 12300 (NotHitBy) each tick it is
// not there; hit by his projectile first, it never got to run 12300.
static void updatePlayerReceivedHitsBeforePendingTargetState(DreamPlayer* p) {
	RegisteredMugenStateMachine* machine = p->mRegisteredStateMachine;
	const int isPendingTargetState = machine && machine->mHasPendingStateInit && machine->mIsUsingTemporaryOtherStateMachine;
	DreamMugenStates* borrowedStates = isPendingTargetState ? machine->mTemporaryStates : NULL;
	const int pendingState = isPendingTargetState ? machine->mState : -1;
	updatePlayerReceivedHits(p);
	if (!isPendingTargetState || p->mIsDestroyed || !isGeneralPlayer(p)) return;
	if (machine->mHasPendingStateInit && machine->mState == pendingState && machine->mTemporaryStates == borrowedStates) return;
	changeDreamHandledStateMachineStateToBorrowedStatesWithoutInit(machine, borrowedStates, pendingState);
	// The hit's state was run at once; this one still runs in its own turn.
	machine->mWasUpdatedOutsideHandler = 0;
}

static int updateSinglePlayerPreStateMachine(DreamPlayer* p);
static int updateSinglePlayerPreStateMachineCB(void* tCaller, void* tData) {
	(void)tCaller;
	DreamPlayer* p = (DreamPlayer*)tData;
	return updateSinglePlayerPreStateMachine(p);
}

static void updateWidthFlag(DreamPlayer* tPlayer) {
	tPlayer->mWidthFlag = 0;
}

static void updateInvisibilityFlag(DreamPlayer* tPlayer) {
	tPlayer->mInvisibilityFlag = 0;
}

static void updateNoJuggleCheckFlag(DreamPlayer* tPlayer) {
	tPlayer->mNoJuggleCheckFlag = 0;
}

static void updatePlayerDrawOffset(DreamPlayer* tPlayer) {
	tPlayer->mDrawOffset.x = 0;
	tPlayer->mDrawOffset.y = 0;

	const auto pos = getMugenAnimationPosition(tPlayer->mAnimationElement);
	const auto basePos = getDreamStageCoordinateSystemOffset(getDreamMugenStageHandlerCameraCoordinateP());
	const auto newPos = basePos + transformDreamCoordinatesVector2D(tPlayer->mCustomSizeData.mDrawOffset.f(), getPlayerCoordinateP(tPlayer), getDreamMugenStageHandlerCameraCoordinateP());
	setMugenAnimationPosition(tPlayer->mAnimationElement, newPos.xyz(pos.z));
}

// As in MUGEN 1.1 (and Ikemen): each tick the players and the helpers of
// helpertype = player move the camera, other helpers only when a ScreenBound
// of theirs says so that tick (Wonder Woman's two camera helpers in her
// invisible jet super: the camera between them, her jet's hits on the
// screen's middle where her opponent was left; it stayed put, they missed).
static void updateCameraFollowingFlags(DreamPlayer* p) {
	const int isFollowing = !p->mIsHelper || p->mIsPlayerTypeHelper;
	p->mIsCameraFollowing.x = p->mIsCameraFollowing.y = isFollowing;
}

static int updateSinglePlayerPreStateMachine(DreamPlayer* p) {
	setProfilingSectionMarkerCurrentFunction();

	// Once a tick, frozen or not (the one pausing is frozen too).
	if (p->mUnhittableTime > 0) p->mUnhittableTime--;
	p->mTimeDilatationNow += p->mTimeDilatation;
	p->mTimeDilatationUpdates = (int)p->mTimeDilatationNow;
	p->mTimeDilatationNow -= p->mTimeDilatationUpdates;
	for (int currentUpdate = 0; currentUpdate < p->mTimeDilatationUpdates; currentUpdate++) {
		if (p->mIsDestroyed) {
			updatePlayerDestruction(p);
			return 1;
		}
		updatePlayerHitOver(p);
		updatePlayerHitShake(p);
		updateHitPause(p);
		updatePlayerReceivedHitsBeforePendingTargetState(p);
		// Destroyed in the state a hit put it in (a helper): gone now.
		if (p->mIsDestroyed) {
			updatePlayerDestruction(p);
			return 1;
		}
		updatePlayerHitData(p);
		updateCameraFollowingFlags(p);
		updateStageBorderPre(p);
		updatePush(p);
		updateWidthFlag(p);
		// A Trans of one tick, before the states set it again, as the
		// other one-tick flags: reset after them it was never drawn (Galactus'
		// eye beams opaque red, not see-through).
		updateTransparencyFlag(p);
		updateInvisibilityFlag(p);
		updateNoJuggleCheckFlag(p);
		updatePlayerDrawOffset(p);

		setDreamHandledStateMachineHardcodedState(p->mRegisteredStateMachine, -1);
		updateAirJumping(p);
		updateJumpFlank(p);
		updateJumping(p);
		updateCrouchingDown(p);
		updateStandingUp(p);
		updateWalking(p);
		updatePositionFreeze(p);
		updateGettingUp(p);
		updateFall(p);
		updateBinding(p);
	}

	list_remove_predicate(&p->mHelpers, updateSinglePlayerPreStateMachineCB, NULL);
	// From a copy, each still there: one's hits can remove another.
	std::vector<DreamPlayer*> projectiles;
	int_map_map(&p->mProjectiles, collectProjectileCB, &projectiles);
	for (DreamPlayer* projectile : projectiles) {
		if (isValidPlayerOrProjectile(projectile)) updateSingleProjectilePreStateMachine(projectile);
	}
	return 0;
}

static void updatePlayersPreStateMachine(void* tData) {
	(void)tData;
	setProfilingSectionMarkerCurrentFunction();
	setDreamStateHandlerTickStart();

	int i;
	for (i = 0; i < 2; i++) {
		updateSinglePlayerPreStateMachine(&gPlayerDefinition.mPlayers[i]);
	}

	updatePushFlags();
}

static void drawSinglePlayer(DreamPlayer* p);

static void drawSinglePlayerCB(void* tCaller, void* tData) {
	(void)tCaller;
	DreamPlayer* p = (DreamPlayer*)tData;
	drawSinglePlayer(p);
}

static void drawPlayerWidthAndCenter(DreamPlayer* p) {
	float sx = getPlayerScreenPositionX(p, getDreamMugenStageHandlerCameraCoordinateP());
	float sy = getPlayerScreenPositionY(p, getDreamMugenStageHandlerCameraCoordinateP());
	
	float x = getPlayerPositionX(p, getDreamMugenStageHandlerCameraCoordinateP());
	float fx = getPlayerFrontX(p, getDreamMugenStageHandlerCameraCoordinateP());
	float bx = getPlayerBackX(p, getDreamMugenStageHandlerCameraCoordinateP());

	float leftX, rightX;
	if (getPlayerIsFacingRight(p)) {
		rightX = sx + (fx - x);
		leftX = sx - (x - bx);
	}
	else {
		rightX = sx + (bx - x);
		leftX = sx - (x - fx);
	}

	Position pa = Vector3D(leftX, sy, WIDTH_LINE_Z);
	Position pb = Vector3D(rightX, sy, WIDTH_LINE_Z);
	drawColoredHorizontalLine(pa, pb, COLOR_DARK_GREEN);
	drawColoredPoint(Vector3D(sx, sy, CENTER_POINT_Z), COLOR_YELLOW);
}

static void drawSinglePlayer(DreamPlayer* p) {
	if (p->mIsDestroyed) return;

	drawPlayerWidthAndCenter(p);


	list_map(&p->mHelpers, drawSinglePlayerCB, NULL);
	//int_map_map(&p->mProjectiles, drawSinglePlayerCB, NULL);
}

void drawPlayers() {
	setProfilingSectionMarkerCurrentFunction();
	if (!gPlayerDefinition.mIsCollisionDebugActive) return;

	int i;
	for (i = 0; i < 2; i++) {
		drawSinglePlayer(&gPlayerDefinition.mPlayers[i]);
	}
}

ActorBlueprint getPreStateMachinePlayersBlueprint() {
	return makeActorBlueprint(NULL, NULL, updatePlayersPreStateMachine);
}

ActorBlueprint getPostStateMachinePlayersBlueprint()
{
	return makeActorBlueprint(NULL, NULL, updatePlayersWithCaller);
}

int hasLoadedPlayerSprites()
{
	return gPlayerDefinition.mHasLoadedSprites;
}

static void handlePlayerHitOverride(DreamPlayer* p, DreamPlayer* tOtherPlayer, int* tNextState) {
	int doesForceAir;
	getMatchingHitOverrideStateNoAndForceAir(p, tOtherPlayer, tNextState, &doesForceAir);
	if (doesForceAir) {
		setPlayerUnguarding(p);
		setPlayerStateType(p, MUGEN_STATE_TYPE_AIR);
		setActiveHitDataAirFall(p, 1);
		p->mIsFalling = getActiveHitDataFall(p) && !getActiveHitDataForceNoFall(p);
	}
}

// A matching HitOverride goes before the attacker's p2stateno, as in MUGEN
// (a boss's armor keeps it out of throws' custom states): Fin Fang Foom's
// (all attacks to his state 9000) let 2002 Rugal's Genocide Cutter take
// his head into Rugal's state 1046 (an animation of Rugal's, the head not
// drawn) and then fall to the floor, away from his body.
static void setPlayerHitStatesPlayer(DreamPlayer* p, DreamPlayer* tOtherPlayer, int tHasMatchingHitOverride) {
	if (tHasMatchingHitOverride) {
		int nextState;
		handlePlayerHitOverride(p, tOtherPlayer, &nextState);
		changePlayerStateToSelf(p, nextState);
	}
	else if (getActiveHitDataPlayer2StateNumber(p) == -1) {

		int nextState;

		if (getPlayerStateType(p) == MUGEN_STATE_TYPE_STANDING) {
			if (isPlayerGuarding(p)) {
				nextState = 150;
			}
			else if (getActiveHitDataGroundType(p) == MUGEN_ATTACK_HEIGHT_TRIP) {
				nextState = 5070;
			}
			else {
				nextState = 5000;
			}
		}
		else if (getPlayerStateType(p) == MUGEN_STATE_TYPE_CROUCHING) {
			if (isPlayerGuarding(p)) {
				nextState = 152;
			}
			else if (getActiveHitDataGroundType(p) == MUGEN_ATTACK_HEIGHT_TRIP) {
				nextState = 5070;
			}
			else {
				nextState = 5010;
			}
		}
		else if (getPlayerStateType(p) == MUGEN_STATE_TYPE_AIR) {
			if (isPlayerGuarding(p)) {
				nextState = 154;
			}
			else {
				nextState = 5020;
			}
		}
		else if (getPlayerStateType(p) == MUGEN_STATE_TYPE_LYING) {
			if (getActiveHitDataGroundType(p) == MUGEN_ATTACK_HEIGHT_TRIP) {
				nextState = 5070;
			}
			else {
				nextState = 5080;
			}
		}
		else {
			logWarningFormat("Unrecognized player state type %d. Defaulting to state 5000.", getPlayerStateType(p));
			nextState = 5000;
		}

		changePlayerStateToSelf(p, nextState);
	}
	else if (getActiveHitDataPlayer2CapableOfGettingPlayer1State(p)) {
		changePlayerStateToOtherPlayerStateMachine(p, tOtherPlayer, getActiveHitDataPlayer2StateNumber(p));
	}
	else {
		changePlayerState(p, getActiveHitDataPlayer2StateNumber(p));
	}
}

static void setPlayerHitStatesNonPlayer(DreamPlayer* p, DreamPlayer* tOtherPlayer, int tHasMatchingHitOverride) {
	if (isPlayerHelper(p) && tHasMatchingHitOverride) {
		int nextState;
		handlePlayerHitOverride(p, tOtherPlayer, &nextState);
		changePlayerStateToSelf(p, nextState);
	}
}

struct SavedPlayerState
{
	// TODO: have to expand this properly in the future, saving game frame state is already on the agenda, probably as part of that
	bool mValid = false;
	FaceDirection mFaceDirection;
	Vector3D mPos;
	Vector3D mVel;
	Vector3D mAcc;
	int mVars[100];
	int mSystemVars[100];
	float mFloatVars[100];
	float mSystemFloatVars[100];
};

static SavedPlayerState savePlayerState(DreamPlayer* p)
{
	auto savedState = SavedPlayerState{ true, p->mFaceDirection, *getHandledPhysicsPositionReference(p->mPhysicsElement), *getHandledPhysicsVelocityReference(p->mPhysicsElement), *getHandledPhysicsAccelerationReference(p->mPhysicsElement) };
	memcpy(savedState.mVars, p->mVars, sizeof(int) * 100);
	memcpy(savedState.mSystemVars, p->mSystemVars, sizeof(int) * 100);
	memcpy(savedState.mFloatVars, p->mFloatVars, sizeof(float) * 100);
	memcpy(savedState.mSystemFloatVars, p->mSystemFloatVars, sizeof(float) * 100);
	return savedState;
}

static void restorePlayerState(DreamPlayer* p, const SavedPlayerState& savedState)
{
	assert(savedState.mValid);
	p->mFaceDirection = savedState.mFaceDirection;
	auto pos = getHandledPhysicsPositionReference(p->mPhysicsElement);
	auto vel = getHandledPhysicsVelocityReference(p->mPhysicsElement);
	auto acc = getHandledPhysicsAccelerationReference(p->mPhysicsElement);
	*pos = savedState.mPos;
	*vel = savedState.mVel;
	*acc = savedState.mAcc;
	memcpy(p->mVars, savedState.mVars, sizeof(int) * 100);
	memcpy(p->mSystemVars, savedState.mSystemVars, sizeof(int) * 100);
	memcpy(p->mFloatVars, savedState.mFloatVars, sizeof(float) * 100);
	memcpy(p->mSystemFloatVars, savedState.mSystemFloatVars, sizeof(float) * 100);
}

static void setPlayerHitStatesForPlayerOrNonPlayer(DreamPlayer* p, DreamPlayer* tOtherPlayer, int tHasMatchingHitOverride) {
	if (isPlayerHelper(p) || isPlayerProjectile(p)) {
		setPlayerHitStatesNonPlayer(p, tOtherPlayer, tHasMatchingHitOverride);
	}
	else {
		setPlayerHitStatesPlayer(p, tOtherPlayer, tHasMatchingHitOverride);
	}
}

static void setPlayerHitStates(DreamPlayer* p, DreamPlayer* tOtherPlayer, int tHasMatchingHitOverride) {
	setProfilingSectionMarkerCurrentFunction();

	SavedPlayerState savedPlayerState;
	if (getActiveHitDataPlayer2StateNumber(p) != -1)
	{
		savedPlayerState = savePlayerState(p);
	}
	const auto stateTypeAtHitTime = getPlayerStateType(p);
	setPlayerHitStatesForPlayerOrNonPlayer(p, tOtherPlayer, tHasMatchingHitOverride);
	// A helper can destroy itself in the state it was just put in (New
	// Kyouki's hit-taking helper leaves its state 5150 that way): nothing
	// more of it then.
	if (!isGeneralPlayer(p) || !isGeneralPlayer(tOtherPlayer)) return;

	// The rest only for a p1stateno: the attacker's new state may have put
	// the one hit somewhere else. Done for every hit, the get-hit state was
	// entered twice in the tick, all it does at time 0 twice (Galactus' fist
	// made two "Damage Check" helpers, and his body, asking for one, never
	// took the damage).
	if (getActiveHitDataPlayer1StateNumber(p) == -1) return;
	int enemyStateBefore = getPlayerState(p);
	{
		// A projectile's p1stateno is for the player that fired it (New
		// Kyouki's Inferno: its projectile takes him into the move's
		// finish); the projectile itself runs no states.
		DreamPlayer* stateReceiver = tOtherPlayer;
		if (isPlayerProjectile(stateReceiver)) stateReceiver = stateReceiver->mParent;
		if (stateReceiver && isPlayer(stateReceiver) && !isPlayerDestroyed(stateReceiver)) {
			changePlayerState(stateReceiver, getActiveHitDataPlayer1StateNumber(p));
		}
	}
	int enemyStateAfter = getPlayerState(p);

	if (enemyStateBefore == enemyStateAfter) {
		const auto hasPlayerMatchingHitOverride = hasMatchingHitOverride(p, tOtherPlayer);
		if (savedPlayerState.mValid)
		{
			restorePlayerState(p, savedPlayerState);
		}
		// Mugen picks the get-hit state once, from the state type the hit landed on. The first assignment has already entered a get-hit state that changes that type (5070 is airborne, and 5000 turns airborne for anyone whose Pos Y is not 0), so it has to be put back before choosing again.
		setPlayerStateType(p, stateTypeAtHitTime);
		setPlayerHitStatesForPlayerOrNonPlayer(p, tOtherPlayer, hasPlayerMatchingHitOverride);
	}
}

enum class HitFlagFlags : uint32_t
{
	LYING =			(1 << 0),
	LOW =			(1 << 1),
	HIGH =			(1 << 2),
	AIR =			(1 << 3),
	FALL =			(1 << 4),
	ONLY_GETHIT =	(1 << 5),
	NO_GETHIT =		(1 << 6)
};

static uint32_t hitFlagsStringToFlags(const char* tFlags)
{
	uint32_t ret = 0u;
	const auto n = int(strlen(tFlags));
	for (int i = 0; i < n; i++)
	{
		switch (tolower((int)(tFlags[i])))
		{
		case 'm':
			ret |= uint32_t(HitFlagFlags::LOW);
			ret |= uint32_t(HitFlagFlags::HIGH);
			break;
		case 'l':
			ret |= uint32_t(HitFlagFlags::LOW);
			break;
		case 'h':
			ret |= uint32_t(HitFlagFlags::HIGH);
			break;
		case 'a':
			ret |= uint32_t(HitFlagFlags::AIR);
			break;
		case 'f':
			ret |= uint32_t(HitFlagFlags::FALL);
			break;
		case 'd':
			ret |= uint32_t(HitFlagFlags::LYING);
			break;
		case '+':
			ret |= uint32_t(HitFlagFlags::ONLY_GETHIT);
			break;
		case '-':
			ret |= uint32_t(HitFlagFlags::NO_GETHIT);
			break;
		default:
			logWarningFormat("Unrecognized hitflag character %c , full string %s\n", tFlags[i], tFlags);
		}
	}
	return ret;
}

static int checkPlayerHitFlagsAndReturnIfHittable(DreamPlayer* tPlayer, const char* tFlags) {
	setProfilingSectionMarkerCurrentFunction();

	const auto flags = hitFlagsStringToFlags(tFlags);
	if ((isPlayerHit(tPlayer) && (flags & uint32_t(HitFlagFlags::NO_GETHIT))) || (!isPlayerHit(tPlayer) && (flags & uint32_t(HitFlagFlags::ONLY_GETHIT)))) return 0;

	// As in MUGEN (and Ikemen): a player in a get-hit state with a fall can
	// only be hit by a HitDef with F, whatever his state type (New Kyouki's R
	// hits with MAD every tick: it took Rugal again and again once he had
	// landed lying down, five hits instead of one).
	if (getPlayerStateMoveType(tPlayer) == MUGEN_STATE_MOVE_TYPE_BEING_HIT && isPlayerFalling(tPlayer) && !(flags & uint32_t(HitFlagFlags::FALL))) return 0;

	const auto type = getPlayerStateType(tPlayer);
	switch (type)
	{
	case MUGEN_STATE_TYPE_STANDING:
		return flags & uint32_t(HitFlagFlags::HIGH);
	case MUGEN_STATE_TYPE_CROUCHING:
		return flags & uint32_t(HitFlagFlags::LOW);
	case MUGEN_STATE_TYPE_AIR:
		if (isPlayerFalling(tPlayer))
		{
			return flags & uint32_t(HitFlagFlags::FALL);
		}
		else
		{
			return flags & uint32_t(HitFlagFlags::AIR);
		}
	case MUGEN_STATE_TYPE_LYING:
		return flags & uint32_t(HitFlagFlags::LYING);
	default:
		logWarningFormat("Unrecognized player type %d. Defaulting to unhittable for flags %s.", type, tFlags);
		return 0;
	}
}

static int checkPlayerHitGuardFlagsAndReturnIfGuardable(DreamPlayer* tPlayer, char* tFlags) {
	setProfilingSectionMarkerCurrentFunction();

	const auto flags = hitFlagsStringToFlags(tFlags);
	const auto type = getPlayerStateType(tPlayer);
	switch (type)
	{
	case MUGEN_STATE_TYPE_STANDING:
		return flags & uint32_t(HitFlagFlags::HIGH);
	case MUGEN_STATE_TYPE_CROUCHING:
		return flags & uint32_t(HitFlagFlags::LOW);
	case MUGEN_STATE_TYPE_AIR:
		return flags & uint32_t(HitFlagFlags::AIR);
	default:
		logWarningFormat("Unrecognized player type %d. Defaulting to unguardable for flags %s.", type, tFlags);
		return 0;
	}
}

static void setPlayerUnguarding(DreamPlayer* p);

static int isPlayerInCorner(DreamPlayer* p, int tIsCheckingRightCorner);

// Corner push as in MUGEN (see Ikemen's checkCornerPush, its legacy mode):
// set on the attacker (not a projectile) only when the one hit, or guarding,
// is already in the corner, with the HitDef's offset for that one's state
// (ground, air, lying, guarding, guarding in the air); updateCornerPush then
// moves the attacker by it. Any attack, any attacker state: specials, supers,
// throws and air attackers were left out, and the hit's velocity was added
// twice over as a velocity, pushing about three times as far.
static void handlePlayerCornerPush(DreamPlayer* p, DreamPlayer* tOtherPlayer) {
	if (isPlayerProjectile(tOtherPlayer)) return;
	if (!isPlayerInCorner(p, getActiveHitDataIsFacingRight(p))) return;

	float pushOffsetX;
	if (isPlayerGuarding(p)) {
		if (getPlayerStateType(p) == MUGEN_STATE_TYPE_AIR) {
			pushOffsetX = getActiveAirGuardCornerPushVelocityOffset(p);
		}
		else {
			pushOffsetX = getActiveGuardCornerPushVelocityOffset(p);
		}
	}
	else if (getPlayerStateType(p) == MUGEN_STATE_TYPE_AIR) {
		pushOffsetX = getActiveAirCornerPushVelocityOffset(p);
	}
	else  if (getPlayerStateType(p) == MUGEN_STATE_TYPE_LYING) {
		pushOffsetX = getActiveDownCornerPushVelocityOffset(p);
	}
	else {
		pushOffsetX = getActiveGroundCornerPushVelocityOffset(p);
	}

	tOtherPlayer->mCornerPushOffset = transformDreamCoordinates(pushOffsetX, getPlayerCoordinateP(p), getPlayerCoordinateP(tOtherPlayer));
}

// Each tick the attacker moves back by its corner push while the other one
// is being hit and still in the corner, and the push shrinks to 0.7 of
// itself (gone under a pixel); none in a super pause, as in MUGEN.
static void updateCornerPush(DreamPlayer* p) {
	if (!p->mCornerPushOffset) return;
	if (isPlayerPaused(p) || isDreamSuperPauseActive()) return;

	DreamPlayer* otherPlayer = getPlayerOtherPlayer(getPlayerRoot(p));
	if (getPlayerStateMoveType(otherPlayer) != MUGEN_STATE_MOVE_TYPE_BEING_HIT) {
		p->mCornerPushOffset = 0;
		return;
	}

	const int coordinateP = getPlayerCoordinateP(p);
	if (isPlayerInCorner(otherPlayer, getPlayerIsFacingRight(p))) {
		const float direction = getPlayerIsFacingRight(p) ? 1.0f : -1.0f;
		setPlayerPositionX(p, getPlayerPositionX(p, coordinateP) + p->mCornerPushOffset * direction, coordinateP);
	}
	p->mCornerPushOffset *= 0.7f;
	if (std::abs(p->mCornerPushOffset) < transformDreamCoordinates(1.0f, 320, coordinateP)) p->mCornerPushOffset = 0;
}

static void setPlayerHitShakePaused(DreamPlayer* p, int tDuration);
static int scaleLifeChange(int tValue, double tMultiplier);
static int clampLifeChange(double tValue);

// A hit's damage with the attack and defense: rounded, at least one point
// when there is any (as MUGEN and Ikemen); a negative one (healing) as is.
static int scaleHitDamage(int tDamage, double tMultiplier) {
	if (tDamage <= 0) {
		const double scaled = tDamage * tMultiplier;
		return clampLifeChange(scaled < 0 ? -floor(-scaled + 0.5) : floor(scaled + 0.5));
	}
	return -scaleLifeChange(-tDamage, tMultiplier);
}

static void addPlayerAsActiveTarget(DreamPlayer* p, DreamPlayer* tNewTarget) {
	if (isPlayerProjectile(tNewTarget)) return;
	// As in MUGEN: whoever a projectile hits becomes a target of the player
	// that fired it (New Kyouki's siren super drags its targets into his
	// own state with TargetState and drains them with TargetLifeAdd).
	if (isPlayerProjectile(p)) {
		p = p->mParent;
		if (!p || !isPlayer(p)) return;
	}

	p->mActiveTargets.insert(std::make_pair(getActiveHitDataHitID(tNewTarget), tNewTarget));
}

static void setPlayerForceStand(DreamPlayer* p) {
	if (getActiveHitDataForceStanding(p)) {
		const auto type = getPlayerStateType(p);
		if (type == MUGEN_STATE_TYPE_CROUCHING) {
			setPlayerStateType(p, MUGEN_STATE_TYPE_STANDING);
		}
	}
}

static void setPlayerHitDataSnap(DreamPlayer* p, DreamPlayer* tAttackingPlayer) {
	if (!getActiveHitDataHasSnap(p)) return;

	const auto offset = getActiveHitDataSnap(p);
	const auto basePos = getPlayerPosition(tAttackingPlayer, getPlayerCoordinateP(p));
	const auto newPos = (getPlayerIsFacingRight(tAttackingPlayer)) ? (basePos + offset) : (basePos - offset);
	setPlayerPositionX(p, newPos.x, getPlayerCoordinateP(p));
	setPlayerPositionY(p, newPos.y, getPlayerCoordinateP(p));
}

static float getPlayerAxisDistanceForTwoReferencesX(DreamPlayer* p1, DreamPlayer* p2, int tCoordinateP);
static float getPlayerAxisDistanceForTwoReferencesY(DreamPlayer* p1, DreamPlayer* p2, int tCoordinateP);

static void setPlayerHitDataDistanceConstraints(DreamPlayer* p, DreamPlayer* tAttackingPlayer) {
	if (!getActiveHitDataHasMinimumDistance(p) && !getActiveHitDataHasMaximumDistance(p)) return;

	const auto basePos = getPlayerPosition(tAttackingPlayer, getPlayerCoordinateP(p));
	const auto distX = getPlayerAxisDistanceForTwoReferencesX(tAttackingPlayer, p, getPlayerCoordinateP(p));
	const auto distY = getPlayerAxisDistanceForTwoReferencesY(tAttackingPlayer, p, getPlayerCoordinateP(p));
	if (getActiveHitDataHasMinimumDistance(p)) {
		const auto minDistance = getActiveHitDataMinimumDistance(p);
		if (distX < minDistance.x) {
			const auto newOffset = (getPlayerIsFacingRight(tAttackingPlayer)) ? minDistance.x : (-minDistance.x);
			setPlayerPositionX(p, basePos.x + newOffset, getPlayerCoordinateP(p));
		}
		if (distY < minDistance.y) {
			setPlayerPositionY(p, basePos.y + minDistance.y, getPlayerCoordinateP(p));
		}
	}
	if (getActiveHitDataHasMaximumDistance(p)) {
		const auto maxDistance = getActiveHitDataMaximumDistance(p);
		if (distX > maxDistance.x) {
			const auto newOffset = (getPlayerIsFacingRight(tAttackingPlayer)) ? maxDistance.x : (-maxDistance.x);
			setPlayerPositionX(p, basePos.x + newOffset, getPlayerCoordinateP(p));
		}
		if (distY > maxDistance.y) {
			setPlayerPositionY(p, basePos.y + maxDistance.y, getPlayerCoordinateP(p));
		}
	}
}


static void setPlayerHitPosition(DreamPlayer* p, DreamPlayer* tAttackingPlayer) {
	setPlayerHitDataSnap(p, tAttackingPlayer);
	setPlayerHitDataDistanceConstraints(p, tAttackingPlayer);
}

static void setPlayerHitPaletteEffects(DreamPlayer* p) {
	const auto duration = getActiveHitDataPaletteEffectTime(p);
	if (!duration) return;
	setPlayerPaletteEffect(p, duration, getActiveHitDataPaletteEffectAddition(p), getActiveHitDataPaletteEffectMultiplication(p), getActiveHitDataPaletteEffectSineAmplitude(p), getActiveHitDataPaletteEffectSinePeriod(p), getActiveHitDataPaletteEffectInvertAll(p), getActiveHitDataPaletteEffectColor(p), 0);
}

static void payJuggleCost(DreamPlayer* p, DreamPlayer* tOtherPlayer);

// A hit that KOs, as in MUGEN 1.1 (Ikemen's "Hit behavior on KO"): it
// makes the one hit fall (forcenofall or not) and, for a player (not a
// helper), adds the KO velocity: on the ground x times ground.gethit.ko.xmul
// when not sent up, then ko.add away from the attacker, y up by ko.add to at
// least ko.ymin. Measured: Kung Fu Man KOed by his 210 (ground.velocity
// -5.5, forcenofall) shakes in 5000, then flies off in 5030 at x -6.13,
// y -6. Here he was put lying down in 5080 the next tick, wherever he was.
static void applyPlayerKOHitBehavior(DreamPlayer* p, DreamPlayer* tOtherPlayer) {
	if (isPlayerGuarding(p) || isPlayerProjectile(p)) return;
	if (isDreamNoKOActive() || (gPlayerDefinition.mIsInTrainingMode && !isPlayerHelper(p))) return;
	const int damage = scaleHitDamage(getActiveHitDataDamage(p), getPlayerAttackMultiplier(tOtherPlayer) * getInvertedPlayerDefenseMultiplier(p));
	if (damage < p->mLife) return;
	if (!getActiveHitDataKill(p) && p->mIsAlive) return;

	p->mIsFalling = 1;
	if (isPlayerHelper(p)) return;
	const auto& velocityData = p->mHeader->mFiles.mConstants.mVelocityData;
	const int coordinateP = getPlayerCoordinateP(p);
	float x = getActiveHitDataVelocityX(p);
	float y = getActiveHitDataVelocityY(p);
	const auto stateType = getPlayerStateType(p);
	auto addAway = [](float tVelocity, float tAdd) {
		if (tVelocity == 0) return tVelocity;
		return tVelocity + tAdd * (tVelocity > 0 ? -1.0f : 1.0f);
	};
	if (stateType == MUGEN_STATE_TYPE_AIR) {
		x = addAway(x, velocityData.mAirGetHitKOAdd.x);
		if (y <= 0) y = std::min(y + velocityData.mAirGetHitKOAdd.y, velocityData.mAirGetHitKOYMinimum);
	}
	else if (stateType != MUGEN_STATE_TYPE_LYING) {
		if (y == 0) x *= velocityData.mGroundGetHitKOXMultiplier;
		x = addAway(x, velocityData.mGroundGetHitKOAdd.x);
		if (y <= 0) y = std::min(y + velocityData.mGroundGetHitKOAdd.y, velocityData.mGroundGetHitKOYMinimum);
	}
	setActiveHitDataVelocityX(p, x, coordinateP);
	setActiveHitDataVelocityY(p, y, coordinateP);
}

static void setPlayerHit(DreamPlayer* p, DreamPlayer* tOtherPlayer, void* tHitData) {
	setProfilingSectionMarkerCurrentFunction();
	const int wasFalling = p->mIsFalling;
	// Already being hit (or in the shake of a hit this frame) by an attack
	// not guarded: the hit adds to its combo (gethitvar(hitcount)).
	const int wasInCombo = (getPlayerStateMoveType(p) == MUGEN_STATE_MOVE_TYPE_BEING_HIT || p->mIsHitShakeActive) && !p->mGetHitVarGuarded;
	setPlayerControl(p, 0);
	stopSoundEffect(parsePlayerSoundEffectChannel(0, p));
	removeExplodsForPlayerAfterHit(p);

	const int wasFacingRightBeforeHit = getPlayerIsFacingRight(p);
	copyHitDataToActive(p, tHitData);

	// p2facing: 1 faces the attacker, -1 away; 0 (the default) leaves the
	// one hit as it was, as in MUGEN 1.1 (measured: KFM hit from behind
	// keeps his back to the attacker through 5000 and 5001) and Ikemen. It
	// always turned him to face the attacker.
	const auto player2ChangeFaceDirectionRelativeToPlayer1 = getActiveHitDataPlayer2ChangeFaceDirectionRelativeToPlayer1(p);
	if (player2ChangeFaceDirectionRelativeToPlayer1 > 0) {
		setPlayerIsFacingRight(p, !getActiveHitDataIsFacingRight(p));
	}
	else if (player2ChangeFaceDirectionRelativeToPlayer1 < 0) {
		setPlayerIsFacingRight(p, getActiveHitDataIsFacingRight(p));
	}
	// Hit with its back to the attacker (facing the way the attacker
	// faces now).
	const int isHitFromBehind = getPlayerIsFacingRight(p) == getPlayerIsFacingRight(tOtherPlayer);

	if (getPlayerUnguardableFlag(tOtherPlayer) || (isPlayerGuarding(p) && !checkPlayerHitGuardFlagsAndReturnIfGuardable(p, getActiveHitDataGuardFlag(p)))) {
		setPlayerUnguarding(p);
	}
	// Guarded only when it lives through the guard's damage, as in MUGEN
	// (Ikemen's guardko): one that would die guarding takes the whole hit,
	// its damage, sparks and states. Measured in MUGEN 1.1: Kung Fu Man at
	// 20 life guarding a 57,30 hit goes to 5000 at 0; here he died in his
	// guard and lay down in 5080. Still a cheese win for the attacker.
	p->mIsTakingGuardKOHit = 0;
	if (isPlayerGuarding(p) && getActiveHitDataGuardKill(p) && !isDreamNoKOActive() && !(gPlayerDefinition.mIsInTrainingMode && !isPlayerHelper(p))) {
		const int guardDamage = scaleHitDamage(getActiveHitDataGuardDamage(p), getPlayerAttackMultiplier(tOtherPlayer) * getInvertedPlayerDefenseMultiplier(p));
		if (guardDamage > 0 && guardDamage >= p->mLife) {
			// Not guarding for this hit (no state change: running state 0
			// now could send it back into a guard state).
			p->mIsGuardingInternally = 0;
			p->mIsTakingGuardKOHit = 1;
		}
	}

	// gethitvar(hitcount), as in MUGEN (and Ikemen): the hits this player
	// has taken in the current combo, kept when it changes state (not the
	// attacker's hitcount; Onslaught scales the damage of its hits by it).
	if (!isPlayerGuarding(p)) {
		p->mGetHitVarHitCount = wasInCombo ? p->mGetHitVarHitCount + 1 : 1;
	}
	p->mGetHitVarGuarded = isPlayerGuarding(p);

	// The hit's velocity, fall and times by the state it lands on, as in
	// MUGEN (see Ikemen's hit handling): airguard.velocity guarding in the
	// air, down.velocity and down.hittime lying on the ground (down.bounce:
	// no bounce off it unless set), and the fall flag kept through a combo.
	// Guarding in the air took guard.velocity with no y, a hit lying down
	// the ground velocity, and a light hit on a falling opponent stopped
	// its fall.
	const int coordinateP = getPlayerCoordinateP(p);
	const auto stateTypeHit = getPlayerStateType(p);
	const int keepsFalling = wasInCombo && wasFalling;
	int hitTime, controlTime;
	if (isPlayerGuarding(p)) {
		hitTime = getActiveHitDataGuardHitTime(p);
		if (stateTypeHit == MUGEN_STATE_TYPE_AIR) {
			setActiveHitDataVelocityX(p, getActiveHitDataAirGuardVelocityX(p), coordinateP);
			setActiveHitDataVelocityY(p, getActiveHitDataAirGuardVelocityY(p), coordinateP);
			controlTime = getActiveHitDataAirGuardControlTime(p);
		}
		else {
			setActiveHitDataVelocityX(p, getActiveHitDataGuardVelocity(p), coordinateP);
			setActiveHitDataVelocityY(p, 0, coordinateP);
			controlTime = getActiveHitDataGuardControlTime(p);
		}
		p->mIsFalling = 0;
	}
	else if (stateTypeHit == MUGEN_STATE_TYPE_AIR) {
		setActiveHitDataVelocityX(p, getActiveHitDataAirVelocityX(p), coordinateP);
		setActiveHitDataVelocityY(p, getActiveHitDataAirVelocityY(p), coordinateP);
		p->mIsFalling = keepsFalling || getActiveHitDataAirFall(p);
		hitTime = controlTime = getActiveHitDataAirHitTime(p);
	}
	else if (stateTypeHit == MUGEN_STATE_TYPE_LYING) {
		p->mIsFalling = keepsFalling || getActiveHitDataFall(p);
		hitTime = controlTime = getActiveHitDataDownHitTime(p);
		if (getPlayerPositionY(p, coordinateP) >= 0) {
			setActiveHitDataVelocityX(p, getActiveHitDataDownVelocityX(p), coordinateP);
			setActiveHitDataVelocityY(p, getActiveHitDataDownVelocityY(p), coordinateP);
			if (!getActiveHitDataDownBounce(p) && getActiveHitDataDownVelocityY(p) != 0) {
				setActiveHitDataFallYVelocity(p, 0, coordinateP);
			}
		}
		else {
			setActiveHitDataVelocityX(p, getActiveHitDataAirVelocityX(p), coordinateP);
			setActiveHitDataVelocityY(p, getActiveHitDataAirVelocityY(p), coordinateP);
		}
	}
	else {
		setPlayerForceStand(p);
		setActiveHitDataVelocityX(p, getActiveHitDataGroundVelocityX(p), coordinateP);
		setActiveHitDataVelocityY(p, getActiveHitDataGroundVelocityY(p), coordinateP);
		p->mIsFalling = keepsFalling || getActiveHitDataFall(p);
		// MUGEN's own workaround (kept by Ikemen): a falling hit on the
		// ground with no y velocity gets a tiny upward one, so that P2 does
		// fall and lie down (New Kyouki's L: Rugal stayed on his feet, and
		// was hit by every one of its blasts instead of every other one).
		if (p->mIsFalling && !getActiveHitDataForceNoFall(p) && getActiveHitDataGroundVelocityY(p) == 0) {
			setActiveHitDataVelocityY(p, -0.001, 320);
		}
		// Sent up, the hit lasts air.hittime.
		hitTime = getActiveHitDataVelocityY(p) != 0 ? getActiveHitDataAirHitTime(p) : getActiveHitDataGroundHitTime(p);
		controlTime = getActiveHitDataGroundHitTime(p);
	}
	p->mIsFalling = p->mIsFalling && !getActiveHitDataForceNoFall(p);
	// The hit's x velocities are meant for one facing the attacker (back,
	// away from it): hit from behind, they still send it away from the
	// attacker. And, as in MUGEN (kept by Ikemen), a high hit from behind
	// plays the low get-hit animation and a low one the high.
	if (isHitFromBehind) {
		p->mActiveHitData.mVelocity.x *= -1;
		p->mActiveHitData.mFallVelocity.x *= -1;
		auto swapHeight = [](MugenAttackHeight tHeight) {
			if (tHeight == MUGEN_ATTACK_HEIGHT_HIGH) return MUGEN_ATTACK_HEIGHT_LOW;
			if (tHeight == MUGEN_ATTACK_HEIGHT_LOW) return MUGEN_ATTACK_HEIGHT_HIGH;
			return tHeight;
		};
		p->mActiveHitData.mGroundType = swapHeight(p->mActiveHitData.mGroundType);
		p->mActiveHitData.mAirType = swapHeight(p->mActiveHitData.mAirType);
	}
	applyPlayerKOHitBehavior(p, tOtherPlayer);
	p->mGetHitVarHitTime = std::max(0, hitTime);
	p->mGetHitVarCtrlTime = controlTime;
	p->mGetHitVarSlideTime = isPlayerGuarding(p) ? getActiveHitDataGuardSlideTime(p) : getActiveHitDataGroundSlideTime(p);
	// gethitvar(animtype): fall.animtype falling, air.animtype in the air,
	// else animtype (back, up or diagup on the ground without being sent up
	// is hard). It was animtype for all of them.
	if (p->mIsFalling) p->mGetHitVarAnimType = getActiveHitDataFallAnimationType(p);
	else if (stateTypeHit == MUGEN_STATE_TYPE_AIR) p->mGetHitVarAnimType = getActiveHitDataAirAnimationType(p);
	else if (getActiveHitDataAnimationType(p) >= MUGEN_HIT_ANIMATION_TYPE_BACK && getActiveHitDataVelocityY(p) == 0) p->mGetHitVarAnimType = MUGEN_HIT_ANIMATION_TYPE_HARD;
	else p->mGetHitVarAnimType = getActiveHitDataAnimationType(p);

	if (!isPlayerGuarding(p)) {
		setPlayerHitPosition(p, tOtherPlayer);
		setPlayerHitPaletteEffects(p);
	}
	handlePlayerCornerPush(p, tOtherPlayer);
	if (wasFalling || p->mIsFalling) payJuggleCost(p, tOtherPlayer);

	int hitShakeDuration, hitPauseDuration;
	int damage;
	int powerUp1;
	int powerUp2;
	if (isPlayerGuarding(p)) {
		damage = scaleHitDamage(getActiveHitDataGuardDamage(p), getPlayerAttackMultiplier(tOtherPlayer) * getInvertedPlayerDefenseMultiplier(p));
		powerUp1 = getActiveHitDataPlayer2GuardPowerAdded(p);
		powerUp2 = getActiveHitDataPlayer1GuardPowerAdded(p);
		hitPauseDuration = getActiveHitDataPlayer1GuardPauseTime(p);
		hitShakeDuration = getActiveHitDataPlayer2GuardPauseTime(p);
	}
	else {
		damage = scaleHitDamage(getActiveHitDataDamage(p), getPlayerAttackMultiplier(tOtherPlayer) * getInvertedPlayerDefenseMultiplier(p));
#ifdef N3DS_TEXTURE_SIM
		if (getenv("DOLMEXICA_PRINT_DAMAGE")) printf("DAMAGEDBG attacker %s state %d fv10 %.2f; hit %d -> %d: attack %.3f (mul %.3f data %.3f) defence mul %.3f super %.3f fall %.3f data %.3f\n", isPlayerHelper(tOtherPlayer) ? "helper" : "root", getPlayerState(tOtherPlayer), getPlayerFloatVariable(tOtherPlayer, 10), getActiveHitDataDamage(p), damage, getPlayerAttackMultiplier(tOtherPlayer), tOtherPlayer->mAttackMultiplier, getPlayerDataAttackFactor(tOtherPlayer), p->mDefenseMultiplier, p->mSuperDefenseMultiplier, p->mFallDefenseMultiplier, getPlayerDataDefenseFactor(p));
#endif
		powerUp1 = getActiveHitDataPlayer2PowerAdded(p);
		powerUp2 = getActiveHitDataPlayer1PowerAdded(p);
		hitPauseDuration = getActiveHitDataPlayer1PauseTime(p);
		hitShakeDuration = getActiveHitDataPlayer2PauseTime(p);
	}

	// kill = 0 (guard.kill guarded): the hit leaves at least 1 life.
	const int canKill = isPlayerGuarding(p) ? getActiveHitDataGuardKill(p) : getActiveHitDataKill(p);
	if (!canKill && damage > 0 && p->mLife > 0 && damage >= p->mLife) {
		damage = p->mLife - 1;
	}

	p->mIsHitShakeActive = 1;
	p->mIsHitOver = 0;

	const auto hasPlayerMatchingHitOverride = hasMatchingHitOverride(p, tOtherPlayer);
	p->mIsHitOverridden = hasPlayerMatchingHitOverride;
	{
		// this hangs on Dreamcast if we don't init it delayed
		static int traceHits = -1;
		if (traceHits < 0) traceHits = getenv("DOLMEXICA_TRACE_HELPERHITS") ? 1 : 0;
		if (traceHits && (isPlayerHelper(p) || isPlayerHelper(tOtherPlayer))) {
			const auto& ov = p->mHitOverrides.mHitOverrides[0];
			printf("TRACE helper-hit: victim(root=%d id=%d helper=%d state=%d) attacker(root=%d id=%d helper=%d state=%d) overrideMatch=%d slot0(active=%d now=%d dur=%d)\n",
				p->mRootID, p->mID, isPlayerHelper(p), getPlayerState(p),
				tOtherPlayer->mRootID, tOtherPlayer->mID, isPlayerHelper(tOtherPlayer), getPlayerState(tOtherPlayer),
				hasPlayerMatchingHitOverride, ov.mIsActive, ov.mNow, ov.mDuration);
			fflush(stdout);
		}
	}
	if (!hasPlayerMatchingHitOverride) {
		addPlayerAsActiveTarget(tOtherPlayer, p);
	}

	p->mCanRecoverFromFall = getActiveHitDataFallRecovery(p);
	p->mRecoverTime = getActiveHitDataFallRecoveryTime(p);
	p->mRecoverTimeSinceHitPause = 0;

	// A new hit ends any hitpause still active from a previous hit, so the hit states are processed unpaused before the new hitpause is applied
	setPlayerUnHitPaused(p);
	setPlayerUnHitPaused(tOtherPlayer);
	const int wasGuarding = isPlayerGuarding(p);
	// p1sprpriority and p2sprpriority, hit or guarded (a projectile's
	// player keeps its own); p1facing and p1getp2facing on a hit: the
	// attacker turns (throws that end facing the other way). Never applied.
	if (!isPlayerProjectile(p)) {
		if (!isPlayerProjectile(tOtherPlayer)) setPlayerSpritePriority(tOtherPlayer, getActiveHitDataPlayer1SpritePriority(p));
		setPlayerSpritePriority(p, getActiveHitDataPlayer2SpritePriority(p));
	}
	if (!wasGuarding && !isPlayerProjectile(tOtherPlayer)) {
		const int getP2Facing = getActiveHitDataPlayer1ChangeFaceDirectionRelativeToPlayer2(p);
		if (getP2Facing) {
			setPlayerIsFacingRight(tOtherPlayer, getP2Facing > 0 ? wasFacingRightBeforeHit : !wasFacingRightBeforeHit);
		}
		else if (isActiveHitDataPlayer1TurningAround(p)) {
			setPlayerIsFacingRight(tOtherPlayer, !getPlayerIsFacingRight(tOtherPlayer));
		}
	}
	DreamPlayer* const root = getPlayerRoot(p);
	const int isProjectileHit = isPlayerProjectile(p);
	setPlayerHitStates(p, tOtherPlayer, hasPlayerMatchingHitOverride);
	// Gone in its new state (a helper destroying itself): the attacker's
	// side of the hit and the damage still count, nothing more of it.
	if (!isGeneralPlayer(p)) {
		if (isGeneralPlayer(tOtherPlayer)) {
			if (wasGuarding) setPlayerMoveGuarded(tOtherPlayer);
			else setPlayerMoveHit(tOtherPlayer);
			setPlayerMoveContactCounterActive(tOtherPlayer);
			addPlayerPower(tOtherPlayer, powerUp2);
			if (hitPauseDuration) setPlayerAttackerHitPaused(tOtherPlayer, hitPauseDuration);
		}
		addPlayerPower(root, powerUp1);
		return;
	}

	if (isPlayerGuarding(p)) {
		setPlayerMoveGuarded(tOtherPlayer);
		p->mLastHitGuarded = 1;
	} else {
		setPlayerMoveHit(tOtherPlayer);
		p->mLastHitGuarded = 0;
	}
	setPlayerMoveContactCounterActive(tOtherPlayer);

	// The damage is the one hit's own, a helper's too (its own life, as in
	// MUGEN: Ikemen's lifeAdd on the getter), and only when the hit left it
	// being hit (a HitOverride into another kind of state takes none). It
	// went to the root: characters whose parts take the hits and pass it on
	// themselves (Galactus' fist, with LifeAdd) took it twice.
	// Taken after its states have run this tick, as in MUGEN (and Ikemen's
	// lifeAdd at the end of the getter's turn): they, and the attacker's
	// before them, see the life it had (Kung Fu Man's "enemy,life" 1000 the
	// tick he is hit, then 943).
	if (!isPlayerProjectile(p) && getPlayerStateMoveType(p) == MUGEN_STATE_MOVE_TYPE_BEING_HIT) {
		p->mPendingHitDamage += damage;
		p->mPendingHitDamageRootID = tOtherPlayer->mRootID;
		p->mIsPendingHitDamageGuardKO = p->mIsPendingHitDamageGuardKO || isPlayerGuarding(p) || p->mIsTakingGuardKOHit;
	}
	p->mIsTakingGuardKOHit = 0;
	addPlayerPower(getPlayerRoot(p), powerUp1);
	addPlayerPower(tOtherPlayer, powerUp2);

	if (hitShakeDuration && isPlayerAlive(p)) {
		setPlayerHitShakePaused(p, hitShakeDuration);
	}

	if (hitPauseDuration) {
		setPlayerAttackerHitPaused(tOtherPlayer, hitPauseDuration);
	}

	p->mIsHitOverWaitActive = 0;
	p->mHitShakeNow = 0;
	p->mHitShakeDuration = hitShakeDuration;
}

static void playPlayerHitSpark(DreamPlayer* p1, DreamPlayer* p2, DreamPlayer* tFileOwner, int tIsInPlayerFile, int tNumber, Position2D tSparkOffset) {
	if (tNumber == -1) return;

	Position pos1 = *getHandledPhysicsPositionReference(p1->mPhysicsElement);
	Position pos2 = *getHandledPhysicsPositionReference(p2->mPhysicsElement);

	Position base;
	if (pos1.x < pos2.x) {
		float width = p1->mFaceDirection == FACE_DIRECTION_RIGHT ? getPlayerFrontWidth(p1, getDreamMugenStageHandlerCameraCoordinateP()) : transformDreamCoordinates(p1->mCustomSizeData.mGroundBackWidth, getPlayerCoordinateP(p1), getDreamMugenStageHandlerCameraCoordinateP());
		base = vecAdd(pos1, Vector3D(width, 0, 0));
	}
	else {
		float width = p1->mFaceDirection == FACE_DIRECTION_LEFT ? getPlayerFrontWidth(p1, getDreamMugenStageHandlerCameraCoordinateP()) : transformDreamCoordinates(p1->mCustomSizeData.mGroundBackWidth, getPlayerCoordinateP(p1), getDreamMugenStageHandlerCameraCoordinateP());
		base = vecAdd(pos1, Vector3D(-width, 0, 0));
	}
	base.y = pos2.y;

	if (!getActiveHitDataIsFacingRight(p1)) {
		tSparkOffset.x = -tSparkOffset.x;
	}

	tSparkOffset = transformDreamCoordinatesVector2D(tSparkOffset, getPlayerCoordinateP(p1), getDreamMugenStageHandlerCameraCoordinateP()) + base.xy();
	playDreamHitSpark(tSparkOffset, tFileOwner, tIsInPlayerFile, tNumber, getActiveHitDataIsFacingRight(p1), getDreamMugenStageHandlerCameraCoordinateP());
}

typedef struct {
	int mFound;
	MugenAttackType mType;
	MugenAttackClass mClass;
} HitDefAttributeFlag2Caller;

static void checkSingleFlag2InHitDefAttributeSlot(HitDefAttributeFlag2Caller* tCaller, const std::string& tFlag) {
	if (tFlag.size() != 2) {
		logWarningFormat("Unable to check hitdef attribute flag %s, invalid size.", tFlag.c_str());
		return;
	}
	if (tFlag[0] != 'a') {
		if (tCaller->mClass == MUGEN_ATTACK_CLASS_NORMAL) {
			if (tFlag[0] != 'n') return;
		}
		else if (tCaller->mClass == MUGEN_ATTACK_CLASS_SPECIAL) {
			if (tFlag[0] != 's') return;
		}
		else if (tCaller->mClass == MUGEN_ATTACK_CLASS_HYPER) {
			if (tFlag[0] != 'h') return;
		}
		else {
			logWarningFormat("Unrecognized attack class %d. Defaulting to not found.", tCaller->mClass);
			return;
		}
	}

	if (tCaller->mType == MUGEN_ATTACK_TYPE_ATTACK) {
		if (tFlag[1] != 'a') return;
	} 
	else if (tCaller->mType == MUGEN_ATTACK_TYPE_PROJECTILE) {
		if (tFlag[1] != 'p') return;
	}
	else if (tCaller->mType == MUGEN_ATTACK_TYPE_THROW) {
		if (tFlag[1] != 't') return;
	}
	else {
		logWarningFormat("Unrecognized attack type %d. Defaulting to not found.", tCaller->mType);
		return;
	}

	tCaller->mFound = 1;
}

// A HitBy or NotHitBy slot against an attack, as MUGEN does it (see Ikemen's
// checkHitBySlot and attrCheck): the state type is the attacker's own, not
// its HitDef's S, C or A (a projectile's is the HitDef's); NotHitBy keeps
// the hit off when the state type or the attack's class and type match,
// HitBy lets it through only when both do. HitBy took either.
static int checkSingleNoHitDefSlot(DreamHitDefAttributeSlot* tSlot, DreamPlayer* p2) {
	if (!tSlot->mIsActive) return 1;

	const DreamMugenStateType type = isPlayerProjectile(p2) ? getHitDataType(p2) : getPlayerStateType(p2);
	int isStateTypeMatching;
	if (type == MUGEN_STATE_TYPE_STANDING) {
		isStateTypeMatching = tSlot->mFlag1.find('s') != tSlot->mFlag1.npos;
	} 
	else if (type == MUGEN_STATE_TYPE_CROUCHING) {
		isStateTypeMatching = tSlot->mFlag1.find('c') != tSlot->mFlag1.npos;
	}
	else if (type == MUGEN_STATE_TYPE_AIR) {
		isStateTypeMatching = tSlot->mFlag1.find('a') != tSlot->mFlag1.npos;
	}
	else {
		// Lying down: no S, C or A to match.
		isStateTypeMatching = 0;
	}

	HitDefAttributeFlag2Caller caller;
	caller.mFound = 0;
	caller.mType = getHitDataAttackType(p2);
	caller.mClass = getHitDataAttackClass(p2);
	for (size_t i = 0; i < tSlot->mFlag2.size(); i++) {
		checkSingleFlag2InHitDefAttributeSlot(&caller, tSlot->mFlag2[i]);
	}

	if (tSlot->mIsHitBy) return isStateTypeMatching && caller.mFound;
	else return !(isStateTypeMatching || caller.mFound);
}

static int checkActiveHitDefAttributeSlots(DreamPlayer* p, DreamPlayer* p2) {
	int i;
	for (i = 0; i < 2; i++) {
		if (!checkSingleNoHitDefSlot(&p->mNotHitBy[i], p2)) return 0;
	}

	return 1;
}

// Juggling as in MUGEN (see Ikemen's hitPrecheck, its projectile hits and
// the hit's juggle points): the one hit keeps, for each attacker, the points
// it has left against it (that attacker's airjuggle at first). A hit may land
// when the attacker's cost fits in them, or when it is not yet the attacker's
// target (a projectile's always checked); the cost is the state's juggle,
// paid once in that state, or a projectile's air.juggle at each hit, and is
// taken off only when the hit lands on one falling before or after it. The
// points went down at each hit looked at, landed or not, only on one in the
// air or lying, and were one count for every attacker.
static DreamPlayer* getJuggleAttacker(DreamPlayer* tAttacker) {
	return isPlayerProjectile(tAttacker) ? tAttacker->mParent : tAttacker;
}

static int getJuggleCost(DreamPlayer* tAttacker) {
	if (isPlayerProjectile(tAttacker)) return getHitDataAirJuggle(tAttacker);
	if (tAttacker->mJuggleChargedStateChange == tAttacker->mRegisteredStateMachine->mStateChangeCount) return 0;
	return getPlayerStateJugglePoints(tAttacker);
}

static int getJuggleLeft(DreamPlayer* p, DreamPlayer* tAttacker) {
	DreamPlayer* attacker = getJuggleAttacker(tAttacker);
	const auto it = p->mJuggleLeftByAttacker.find(getPlayerUniqueID(attacker));
	return it == p->mJuggleLeftByAttacker.end() ? getPlayerDataAirjuggle(attacker) : it->second;
}

// For tests: the juggle points p has left against tAttacker.
int getPlayerJuggleLeftForTesting(DreamPlayer* p, DreamPlayer* tAttacker) {
	return getJuggleLeft(p, tAttacker);
}

static int hasPlayerAsTarget(DreamPlayer* tAttacker, DreamPlayer* p) {
	for (const auto& target : tAttacker->mActiveTargets) {
		if (target.second == p) return 1;
	}
	return 0;
}

static int isIgnoredBecauseOfJuggle(DreamPlayer* p, DreamPlayer* tOtherPlayer, PlayerHitData* /*tReceivedHitData*/) {
	if (getJuggleAttacker(tOtherPlayer)->mNoJuggleCheckFlag) return 0;
	if (!isPlayerProjectile(tOtherPlayer) && !hasPlayerAsTarget(tOtherPlayer, p)) return 0;
	return getJuggleCost(tOtherPlayer) > getJuggleLeft(p, tOtherPlayer);
}

static void payJuggleCost(DreamPlayer* p, DreamPlayer* tOtherPlayer) {
	if (!getJuggleAttacker(tOtherPlayer)->mNoJuggleCheckFlag) {
		p->mJuggleLeftByAttacker[getPlayerUniqueID(getJuggleAttacker(tOtherPlayer))] = getJuggleLeft(p, tOtherPlayer) - getJuggleCost(tOtherPlayer);
	}
	if (!isPlayerProjectile(tOtherPlayer)) tOtherPlayer->mJuggleChargedStateChange = tOtherPlayer->mRegisteredStateMachine->mStateChangeCount;
}

static void playPlayerHitSound(DreamPlayer* p, void(*tFunc)(DreamPlayer*,int*,Vector2DI*)) {
	setProfilingSectionMarkerCurrentFunction();
	int isInPlayerFile;
	Vector2DI sound;
	tFunc(p, &isInPlayerFile, &sound);

	MugenSounds* soundFile;
	if (isInPlayerFile) {
		soundFile = getPlayerSounds(p);
	}
	else {
		soundFile = getDreamCommonSounds();
	}

	tryPlayMugenSoundAdvanced(soundFile, sound.x, sound.y, getPlayerMidiVolumeForPrism(p));
}

static void increaseDisplayedComboCounter(DreamPlayer* p, int tValue) {
	p->mDisplayedComboCounter += tValue;
	setComboUIDisplay(p->mRootID, p->mDisplayedComboCounter);

}

static int isReversalDefActiveForHit(DreamPlayer* p, DreamPlayer* tOtherPlayer) {
	if (!isHitDataReversalDefActive(p)) return 0;
	if (isPlayerProjectile(tOtherPlayer)) return 0;
	if (!checkSingleNoHitDefSlot(getHitDataReversalDefReversalAttribute(p), tOtherPlayer)) return 0;
	if (p->mReceivedReversalDefPlayers.find(tOtherPlayer) == p->mReceivedReversalDefPlayers.end()) return 0;
	return 1;
}

static void handleReversalDefHit(DreamPlayer* p, DreamPlayer* tOtherPlayer) {
	const auto hitPauseDuration = getReversalDefPlayer1PauseTime(p);
	const auto hitShakeDuration = getReversalDefPlayer2PauseTime(p);

	// p2facing, the sprite priorities and getpower (below), as MUGEN 1.1
	// does them on a reversal (measured: getpower 100 gave the one
	// reversing 100 power, givepower gave the other nothing; p2facing -1
	// turned the other to face the way the one reversing faces). They were
	// not read. Before the new states, whose own sprpriority wins.
	setPlayerSpritePriority(p, getReversalDefPlayer1SpritePriority(p));
	setPlayerSpritePriority(tOtherPlayer, getReversalDefPlayer2SpritePriority(p));
	const int p2Facing = getReversalDefPlayer2Facing(p);
	if (p2Facing > 0) setPlayerIsFacingRight(tOtherPlayer, !getPlayerIsFacingRight(p));
	else if (p2Facing < 0) setPlayerIsFacingRight(tOtherPlayer, getPlayerIsFacingRight(p));

	if (hasReversalDefP2StateNo(p)) {
		changePlayerStateToOtherPlayerStateMachine(tOtherPlayer, p, getReversalDefP2StateNo(p));
	}
	if (hasReversalDefP1StateNo(p)) {
		changePlayerStateToSelf(p, getReversalDefP1StateNo(p));
	}

	// Either may be gone in its new state (a helper destroying itself): the
	// rest only for those still there. Wonder Woman's reversal of a Poison
	// Ivy helper's attack went on with the helper destroyed (its hit data
	// read after it was let go: the simulator's assertion; on the console,
	// what was left there, the fight frozen).
	if (!isGeneralPlayer(p)) return;
	const int isOtherStillThere = isGeneralPlayer(tOtherPlayer);

	playPlayerHitSound(p, getReversalDefHitSound);
	addPlayerPower(p, getReversalDefGetPower(p));
	if (isOtherStillThere) {
		playPlayerHitSpark(p, tOtherPlayer, p, isReversalDefSparkInPlayerFile(p), getReversalDefSparkNumber(p), getActiveHitDataSparkXY(p) + getReversalDefSparkXY(p));
		addPlayerAsActiveTarget(p, tOtherPlayer);
	}

	if (isOtherStillThere && hitShakeDuration && isPlayerAlive(tOtherPlayer)) {
		setPlayerHitPaused(tOtherPlayer, hitShakeDuration);
	}

	if (hitPauseDuration) {
		setPlayerAttackerHitPaused(p, hitPauseDuration);
	}

	if (!isOtherStillThere) return;
	tOtherPlayer->mMoveReversed = 1;
	tOtherPlayer->mWereMoveCountersJustSet = 1;
}

static int isPlayerHitStillValidAfterReceive(DreamPlayer* tOtherPlayer) {
	if (!isValidPlayerOrProjectile(tOtherPlayer)) return 0;
	if (!isInOwnStateMachine(getPlayerRoot(tOtherPlayer)->mRegisteredStateMachine)) return 0;
	return 1;
}

static int checkHitPriorityTypeDisablingHit(const PlayerHitData& tGettingHitData, const PlayerHitData& tOtherHitData) {
	if (tGettingHitData.mPriorityType == MUGEN_HIT_PRIORITY_DODGE) return 1;
	if (tGettingHitData.mPriorityType == MUGEN_HIT_PRIORITY_MISS) return 1;
	if (tOtherHitData.mPriorityType == MUGEN_HIT_PRIORITY_DODGE) return 1;
	return 0;
}

static int isHitDisabledDueToPriority(DreamPlayer* p, DreamPlayer* tOtherPlayer, const PlayerHitData& tGettingHitData) {
	for (const auto& tOtherHitData : tOtherPlayer->mReceivedHitData) {
		if (tOtherHitData.mPlayer != p) continue;
		if (tGettingHitData.mPriority > tOtherHitData.mPriority) continue;
		if (checkHitPriorityTypeDisablingHit(tGettingHitData, tOtherHitData)) return 1;
	}
	return 0;
}

static int isProjectileHitDisabledDueToPriority(DreamPlayer* tHitProjectile, DreamPlayer* tAttackingProjectile) {
	if (!isPlayerProjectile(tHitProjectile) || !isPlayerProjectile(tAttackingProjectile)) return 0;

	const auto prioHit = getProjectilePriority(tHitProjectile);
	const auto prioAttack = getProjectilePriority(tAttackingProjectile);
	return prioHit > prioAttack;
}

static void playerHitEval(DreamPlayer* p, PlayerHitData& tHitDataReference) {
	setProfilingSectionMarkerCurrentFunction();
	if (!isValidPlayerOrProjectile(p)) return;
	void* hitData = (void*)&tHitDataReference;
	DreamPlayer* otherPlayer = getReceivedHitDataPlayer(hitData);

	if (!isPlayerHitStillValidAfterReceive(otherPlayer)) return;
	if (!checkPlayerHitFlagsAndReturnIfHittable(p, tHitDataReference.mHitFlag)) return;
	if (isHitDisabledDueToPriority(p, otherPlayer, tHitDataReference)) return;
	if (isReversalDefActiveForHit(p, otherPlayer)) {
		handleReversalDefHit(p, otherPlayer);
		return;
	}
	if (isProjectileHitDisabledDueToPriority(p, otherPlayer)) {
		reduceProjectilePriorityAndResetHitData(p);
		return;
	}

	setPlayerHit(p, otherPlayer, hitData);
	if (!isGeneralPlayer(p) || !isValidPlayerOrProjectile(otherPlayer)) return;   // gone in its new state

	const auto playerGuarding = isPlayerGuarding(p);
	if (playerGuarding) {
		playPlayerHitSound(p, getActiveHitDataGuardSound);
		playPlayerHitSpark(p, otherPlayer, otherPlayer, isActiveHitDataGuardSparkInPlayerFile(p), getActiveHitDataGuardSparkNumber(p), getActiveHitDataSparkXY(p));
	}
	else {
		// numhits: what the hit adds to HitCount and the combo counter.
		increasePlayerHitCount(otherPlayer, getActiveHitDataNumberOfHits(p));
		increaseDisplayedComboCounter(getPlayerOtherPlayer(p), getActiveHitDataNumberOfHits(p));
		playPlayerHitSound(p, getActiveHitDataHitSound);
		playPlayerHitSpark(p, otherPlayer, otherPlayer, isActiveHitDataSparkInPlayerFile(p), getActiveHitDataSparkNumber(p), getActiveHitDataSparkXY(p));
		setEnvironmentShake(getActiveHitDataEnvironmentShakeTime(p), getActiveHitDataEnvironmentShakeFrequency(p), getActiveHitDataEnvironmentShakeAmplitude(p), getActiveHitDataEnvironmentShakePhase(p), getPlayerCoordinateP(p));
	}

	const auto isOtherPlayerProjectile = isPlayerProjectile(otherPlayer);
	if (isPlayerProjectile(otherPlayer) && (!isPlayerProjectile(p) || isProjectileHitDisabledDueToPriority(p, otherPlayer))) {
		handleProjectileHit(otherPlayer, playerGuarding, isPlayerProjectile(p));
	}

	if (isPlayerProjectile(p)) {
		handleProjectileHit(p, 0, isOtherPlayerProjectile);
	}
}

static void updatePlayerReceivedHits(DreamPlayer* p) {
	setProfilingSectionMarkerCurrentFunction();
	auto hitListCopy = p->mReceivedHitData;
	stl_list_map(hitListCopy, playerHitEval, p);
}

static void clearPlayerReceivedHits(DreamPlayer* p) {
	p->mReceivedHitData.clear();
	p->mReceivedReversalDefPlayers.clear();
}

static int isValidAffectTeam(DreamPlayer* p, DreamPlayer* attackingPlayer) {
	const auto affectTeam = getHitDataAffectTeam(attackingPlayer);
	if (affectTeam == MUGEN_AFFECT_TEAM_ENEMY) return p->mRootID != attackingPlayer->mRootID;
	else if (affectTeam == MUGEN_AFFECT_TEAM_FRIENDLY) return p->mRootID == attackingPlayer->mRootID;
	else return 1;
}

static int isPlayerStateMachineValid(DreamPlayer* p) {
	return isValidDreamRegisteredStateMachine(p->mRegisteredStateMachine);
}

// chainid and nochainid, as in MUGEN (see Ikemen's attrCheck): a HitDef
// with a chainid only hits one being hit by a hit with that id; one being
// hit by this player with an id in nochainid is not hit. Never checked.
static int isChainAllowingHit(DreamPlayer* p, DreamPlayer* tAttacker, const PlayerHitData* tHitData) {
	const int isBeingHit = getPlayerStateMoveType(p) == MUGEN_STATE_MOVE_TYPE_BEING_HIT || p->mIsHitShakeActive;
	const int currentHitID = isBeingHit ? p->mActiveHitData.mHitID : 0;
	if (tHitData->mChainID >= 0 && currentHitID != tHitData->mChainID) return 0;
	if (isBeingHit && p->mActiveHitData.mPlayer == tAttacker) {
		if (tHitData->mNoChainIDs.x >= 0 && currentHitID == tHitData->mNoChainIDs.x) return 0;
		if (tHitData->mNoChainIDs.y >= 0 && currentHitID == tHitData->mNoChainIDs.y) return 0;
	}
	return 1;
}

void playerHitCB(void* tData, void* tHitData, int /*tOtherCollisionList*/)
{
	DreamPlayer* p = (DreamPlayer*)tData;
	if (p->mIsDestroyed) return;

	PlayerHitData* receivedHitData = (PlayerHitData*)tHitData;
	DreamPlayer* otherPlayer = getReceivedHitDataPlayer(receivedHitData);

	if (!isValidPlayerOrProjectile(otherPlayer)) return;
	if (!isValidAffectTeam(p, otherPlayer)) return;
#ifndef __3DS__
	static int traceRejects = -1;
	if (traceRejects < 0) traceRejects = getenv("DOLMEXICA_TRACE_REJECTS") ? 1 : 0;
	const char* rejected = NULL;
	if (traceRejects) {
		if (isPlayerProjectile(otherPlayer) && (!canProjectileHit(otherPlayer) || !isPlayerStateMachineValid(otherPlayer))) rejected = "projectile";
		else if (!isInOwnStateMachine(getPlayerRoot(otherPlayer)->mRegisteredStateMachine)) rejected = "custom state";
		else if (p->mUnhittableTime > 0) rejected = "unhittable";
		else if (!isReceivedHitDataActive(receivedHitData)) rejected = "hitdata inactive";
		else if (!checkActiveHitDefAttributeSlots(p, otherPlayer)) rejected = "nothitby/hitby";
		else if (isIgnoredBecauseOfHitOverride(p, otherPlayer)) rejected = "hitoverride";
		else if (isIgnoredBecauseOfJuggle(p, otherPlayer, receivedHitData)) rejected = "juggle";
		else if (getDreamTimeSinceKO() > getOverHitTime()) rejected = "ko";
		if (rejected) printf("REJECT %s: p root %d id %d state %d <- attacker root %d id %d state %d (slots: %d %s %s %d %d | %d %s %s %d %d)\n", rejected, p->mRootID, p->mID, getPlayerState(p), otherPlayer->mRootID, otherPlayer->mID, getPlayerState(otherPlayer),
			p->mNotHitBy[0].mIsActive, p->mNotHitBy[0].mIsHitBy ? "hitby" : "nothitby", p->mNotHitBy[0].mFlag1.c_str(), p->mNotHitBy[0].mTime, p->mNotHitBy[0].mNow,
			p->mNotHitBy[1].mIsActive, p->mNotHitBy[1].mIsHitBy ? "hitby" : "nothitby", p->mNotHitBy[1].mFlag1.c_str(), p->mNotHitBy[1].mTime, p->mNotHitBy[1].mNow);
		else printf("ACCEPT: p root %d id %d state %d <- attacker root %d id %d state %d\n", p->mRootID, p->mID, getPlayerState(p), otherPlayer->mRootID, otherPlayer->mID, getPlayerState(otherPlayer));
	}
#endif
	if (isPlayerProjectile(p) && (!isPlayerProjectile(otherPlayer) || !isPlayerStateMachineValid(p))) return;
	if (isPlayerProjectile(otherPlayer) && (!canProjectileHit(otherPlayer) || !isPlayerStateMachineValid(otherPlayer))) return;
	if (!isInOwnStateMachine(getPlayerRoot(otherPlayer)->mRegisteredStateMachine)) return;
	// Hits land during a Pause or SuperPause too, as in MUGEN (one moving
	// in its movetime hits the frozen one); only the one a SuperPause makes
	// unhittable is not hit.
	if (p->mUnhittableTime > 0) return;

	if (!isReceivedHitDataActive(receivedHitData)) return;
	if (!checkActiveHitDefAttributeSlots(p, otherPlayer)) return;
	if (isIgnoredBecauseOfHitOverride(p, otherPlayer)) return;
	if (isIgnoredBecauseOfJuggle(p, otherPlayer, receivedHitData)) return;
	if (getDreamTimeSinceKO() > getOverHitTime()) return;
	
	if (!isChainAllowingHit(p, otherPlayer, receivedHitData)) return;

	// A HitDef with hitonce = 0 (MUGEN's default but for throws) stays
	// active for others: the opponent's helpers next to him are hit by the
	// same attack. Each one only once, until the HitDef is set again.
	if (!isPlayerProjectile(otherPlayer) && !isHitDataHittingOnce(receivedHitData)) {
		auto& contacts = otherPlayer->mHitDefContacts;
		if (std::find(contacts.begin(), contacts.end(), p->mUniqueID) != contacts.end()) return;
		contacts.push_back(p->mUniqueID);
		p->mReceivedHitData.push_back(*receivedHitData);
		return;
	}

	PlayerHitData copyHitData = *receivedHitData;
	setReceivedHitDataInactive(tHitData);
	p->mReceivedHitData.push_back(copyHitData);
}

void playerReversalHitCB(void* tData, void* tHitData, int tOtherCollisionList)
{
	DreamPlayer* p = (DreamPlayer*)tData;
	if (p->mIsDestroyed) return;
	if (tOtherCollisionList != getDreamPlayerAttackCollisionList(getPlayerOtherPlayer(p))->mID) return;
	PlayerHitData* receivedHitData = (PlayerHitData*)tHitData;
	const auto otherPlayer = receivedHitData->mPlayer;
	if (otherPlayer->mIsDestroyed) return;
	p->mReceivedReversalDefPlayers.insert(otherPlayer);
}

void setPlayerDefinitionPath(int i, const char * tDefinitionPath)
{
	strcpy(gPlayerDefinition.mPlayerHeader[i].mFiles.mDefinitionPath, tDefinitionPath);
}

void getPlayerDefinitionPath(char* tDst, int i)
{
	strcpy(tDst, gPlayerDefinition.mPlayerHeader[i].mFiles.mDefinitionPath);
}

void setPlayerPreferredPalette(int i, int tPalette)
{
	gPlayerDefinition.mPlayers[i].mPreferredPalette = tPalette;
}

void setPlayerPreferredPaletteRandom(int i)
{
	gPlayerDefinition.mPlayers[i].mPreferredPalette = -1;
}

// The select screen's choices: a palette by its number (pal1 to pal12 in
// the character's .def, not through pal.defaults) and the computer's level.
// The game modes set palettes and levels again after the select screen
// (watch mode before each fight); these stay over them until cleared.
void setPlayerSelectedPalette(int i, int tPalette)
{
	gPlayerDefinition.mSelectedPalette[i] = tPalette;
}

int getPlayerSelectedPalette(int i)
{
	return gPlayerDefinition.mSelectedPalette[i];
}

void setPlayerSelectedAILevel(int i, int tLevel)
{
	gPlayerDefinition.mSelectedAILevel[i] = tLevel;
	if (tLevel && getRootPlayer(i)->mAILevel) getRootPlayer(i)->mAILevel = tLevel;
}

void clearPlayerSelections()
{
	for (int i = 0; i < 2; i++) {
		gPlayerDefinition.mSelectedPalette[i] = 0;
		gPlayerDefinition.mSelectedAILevel[i] = 0;
	}
}

DreamPlayer * getRootPlayer(int i)
{
	return &gPlayerDefinition.mPlayers[i];
}

DreamPlayer * getPlayerRoot(DreamPlayer* p)
{
	return p->mRoot;
}

DreamPlayer * getPlayerParent(DreamPlayer* p)
{
	if (!p->mParent) {
		logWarningFormat("%d %d trying to access parents as root. Returning self.\n", p->mRootID, p->mID);
		return p;
	}
	return p->mParent;
}

int getPlayerState(DreamPlayer* p)
{
	return getDreamRegisteredStateState(p->mRegisteredStateMachine);
}

int getPlayerPreviousState(DreamPlayer* p)
{
	return getDreamRegisteredStatePreviousState(p->mRegisteredStateMachine);
}

int getPlayerStateJugglePoints(DreamPlayer* p)
{
	return getDreamRegisteredStateJugglePoints(p->mRegisteredStateMachine);;
}

DreamMugenStateType getPlayerStateType(DreamPlayer* p)
{
	return p->mStateType;
}

void setPlayerStateType(DreamPlayer* p, DreamMugenStateType tType)
{
	if (tType == MUGEN_STATE_TYPE_UNCHANGED) {
		return;
	}

	p->mStateType = tType;
}

DreamMugenStateMoveType getPlayerStateMoveType(DreamPlayer* p)
{
	return p->mMoveType;
}

void setPlayerStateMoveType(DreamPlayer* p, DreamMugenStateMoveType tType)
{
	if (tType == MUGEN_STATE_MOVE_TYPE_UNCHANGED) return;

	p->mMoveType = tType;
}

int getPlayerControl(DreamPlayer* p)
{
	return p->mIsInControl;
}

void setPlayerControl(DreamPlayer* p, int tNewControl)
{
	p->mIsInControl = tNewControl;
}


DreamMugenStatePhysics getPlayerPhysics(DreamPlayer* p) {
	return p->mStatePhysics;
}

void setPlayerPhysics(DreamPlayer* p, DreamMugenStatePhysics tNewPhysics)
{
	if (tNewPhysics == MUGEN_STATE_PHYSICS_UNCHANGED) {
		return;
	}
	else if (tNewPhysics == MUGEN_STATE_PHYSICS_STANDING) {
		// Prism takes off this fraction of the velocity every tick; MUGEN's
		// friction is what is kept (0.85 kept 15% of it: a VelAdd of 1.7
		// moved New Kyouki 2 pixels instead of about 5, and his rush missed).
		setHandledPhysicsDragCoefficient(p->mPhysicsElement, Vector3D(1.0f - p->mHeader->mFiles.mConstants.mMovementData.mStandFiction, 0, 0));
		setHandledPhysicsGravity(p->mPhysicsElement, Vector3D(0, 0, 0));
		Velocity* vel = getHandledPhysicsVelocityReference(p->mPhysicsElement);
		Acceleration* acc = getHandledPhysicsAccelerationReference(p->mPhysicsElement);
		
		vel->y = 0;
		acc->y = 0;
	}
	else if (tNewPhysics == MUGEN_STATE_PHYSICS_CROUCHING) {
		setHandledPhysicsDragCoefficient(p->mPhysicsElement, Vector3D(1.0f - p->mHeader->mFiles.mConstants.mMovementData.mCrouchFriction, 0, 0));
		setHandledPhysicsGravity(p->mPhysicsElement, Vector3D(0, 0, 0));
		Position* pos = getHandledPhysicsPositionReference(p->mPhysicsElement);
		Velocity* vel = getHandledPhysicsVelocityReference(p->mPhysicsElement);
		Acceleration* acc = getHandledPhysicsAccelerationReference(p->mPhysicsElement);

		pos->y = 0;
		vel->y = 0;
		acc->y = 0;
	}
	else if (tNewPhysics == MUGEN_STATE_PHYSICS_NONE) {
		setHandledPhysicsDragCoefficient(p->mPhysicsElement, Vector3D(0, 0, 0));
		setHandledPhysicsGravity(p->mPhysicsElement, Vector3D(0, 0, 0));


		if (getPlayerStateType(p) == MUGEN_STATE_TYPE_LYING) {
			Acceleration* acc = getHandledPhysicsAccelerationReference(p->mPhysicsElement);
			acc->y = 0;
		}
	}
	else if (tNewPhysics == MUGEN_STATE_PHYSICS_AIR) {
		setHandledPhysicsDragCoefficient(p->mPhysicsElement, Vector3D(0, 0, 0));
		setHandledPhysicsGravity(p->mPhysicsElement, Vector3D(0, transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mVerticalAcceleration, getPlayerCoordinateP(p), getDreamMugenStageHandlerCameraCoordinateP()), 0));

		if (tNewPhysics != p->mStatePhysics) {
			setPlayerNoLandFlag(p);			
		}

		if (p->mStatePhysics == MUGEN_STATE_PHYSICS_STANDING || p->mStatePhysics == MUGEN_STATE_PHYSICS_CROUCHING) {
			p->mAirJumpCounter = 0;
			p->mJumpFlank = 0;
		}
	}
	else {
		logWarningFormat("Unrecognized physics state %d. Defaulting to unchanged.", tNewPhysics);
		return;
	}

	p->mStatePhysics = tNewPhysics;
}

int getPlayerMoveContactCounter(DreamPlayer* p)
{
	return p->mMoveContactCounter;
}

static void increaseComboCounter(DreamPlayer* p, int tAmount) {

	p->mComboCounter += tAmount;
}

static void resetComboCounter(DreamPlayer* p) {
	if (!getPlayerControl(p)) return;

	p->mComboCounter = 0;
}

void resetPlayerMoveContactCounter(DreamPlayer* p)
{
	p->mMoveContactCounter = 0;
	resetComboCounter(p);
}

void setPlayerMoveContactCounterActive(DreamPlayer* p) {
	p->mMoveContactCounter = 1;
	p->mWereMoveCountersJustSet = 1;
	increaseComboCounter(p, 1);
}

int getPlayerVariable(DreamPlayer* p, int tIndex)
{
	return p->mVars[tIndex];
}

int * getPlayerVariableReference(DreamPlayer* p, int tIndex)
{
	return &p->mVars[tIndex];
}

void setPlayerVariable(DreamPlayer* p, int tIndex, int tValue)
{
	p->mVars[tIndex] = tValue;
}

void addPlayerVariable(DreamPlayer* p, int tIndex, int tValue)
{
	int cur = getPlayerVariable(p, tIndex);
	cur += tValue;
	setPlayerVariable(p, tIndex, cur);
}

int getPlayerSystemVariable(DreamPlayer* p, int tIndex)
{
	return p->mSystemVars[tIndex];
}

void setPlayerSystemVariable(DreamPlayer* p, int tIndex, int tValue)
{
	p->mSystemVars[tIndex] = tValue;
}

void addPlayerSystemVariable(DreamPlayer* p, int tIndex, int tValue)
{
	int cur = getPlayerSystemVariable(p, tIndex);
	cur += tValue;
	setPlayerSystemVariable(p, tIndex, cur);
}

float getPlayerFloatVariable(DreamPlayer* p, int tIndex)
{
	return p->mFloatVars[tIndex];
}

void setPlayerFloatVariable(DreamPlayer* p, int tIndex, float tValue)
{
	p->mFloatVars[tIndex] = tValue;
}

void addPlayerFloatVariable(DreamPlayer* p, int tIndex, float tValue)
{
	float cur = getPlayerFloatVariable(p, tIndex);
	cur += tValue;
	setPlayerFloatVariable(p, tIndex, cur);
}

float getPlayerSystemFloatVariable(DreamPlayer* p, int tIndex)
{
	return p->mSystemFloatVars[tIndex];
}

void setPlayerSystemFloatVariable(DreamPlayer* p, int tIndex, float tValue)
{
	p->mSystemFloatVars[tIndex] = tValue;
}

void addPlayerSystemFloatVariable(DreamPlayer* p, int tIndex, float tValue)
{
	float cur = getPlayerSystemFloatVariable(p, tIndex);
	cur += tValue;
	setPlayerSystemFloatVariable(p, tIndex, cur);
}

int getPlayerTimeInState(DreamPlayer* p)
{
	return getDreamRegisteredStateTimeInState(p->mRegisteredStateMachine);
}

int getPlayerAnimationNumber(DreamPlayer* p)
{
	return getMugenAnimationAnimationNumber(p->mAnimationElement);
}

int getPlayerAnimationStep(DreamPlayer* p) {
	return getMugenAnimationAnimationStep(p->mAnimationElement);
}

int getPlayerAnimationStepAmount(DreamPlayer* p) {
	return getMugenAnimationAnimationStepAmount(p->mAnimationElement);
}

int getPlayerAnimationStepDuration(DreamPlayer* p)
{
	return getMugenAnimationAnimationStepDuration(p->mAnimationElement);
}

int getPlayerAnimationTimeDeltaUntilFinished(DreamPlayer* p)
{
	if (isMugenAnimationDurationInfinite(p->mAnimationElement)) {
		return getMugenAnimationTime(p->mAnimationElement);
	}
	else {
		return -getMugenAnimationRemainingAnimationTime(p->mAnimationElement);
	}
}

int isPlayerAnimationTimeInfinite(DreamPlayer* p)
{
	return isMugenAnimationDurationInfinite(p->mAnimationElement);
}

int hasPlayerAnimationLooped(DreamPlayer* p)
{
	return hasMugenAnimationLooped(p->mAnimationElement);
}

int getPlayerAnimationDuration(DreamPlayer* p) {
	return getMugenAnimationDuration(p->mAnimationElement);
}

int getPlayerAnimationTime(DreamPlayer* p) {
	return getMugenAnimationTime(p->mAnimationElement);
}

int getPlayerSpriteGroup(DreamPlayer* p) {
	return getMugenAnimationSprite(p->mAnimationElement).x;
}

int getPlayerSpriteElement(DreamPlayer* p) {
	return getMugenAnimationSprite(p->mAnimationElement).y;
}

Vector2D getPlayerPosition(DreamPlayer* p, int tCoordinateP)
{
	return Vector2D(getPlayerPositionX(p, tCoordinateP), getPlayerPositionY(p, tCoordinateP));
}

float getPlayerPositionBasedOnScreenCenterX(DreamPlayer* p, int tCoordinateP)
{
	const auto pos = getDreamStageCenterOfScreenBasedOnPlayer(tCoordinateP);
	const auto ret = getPlayerPosition(p, tCoordinateP) - pos;
	return ret.x;
}

float getPlayerScreenPositionX(DreamPlayer* p, int tCoordinateP)
{
	float physicsPosition = getHandledPhysicsPositionReference(p->mPhysicsElement)->x;
	float cameraPosition = getDreamMugenStageHandlerCameraPositionReference()->x;
	float animationPosition = getMugenAnimationPosition(p->mAnimationElement).x;
	float unscaledPosition = physicsPosition + animationPosition - cameraPosition;
	return transformDreamCoordinates(unscaledPosition, getDreamMugenStageHandlerCameraCoordinateP(), tCoordinateP);
}

float getPlayerPositionX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(getHandledPhysicsPositionReference(p->mPhysicsElement)->x, getDreamMugenStageHandlerCameraCoordinateP(), tCoordinateP);
}

float getPlayerPositionBasedOnStageFloorY(DreamPlayer* p, int tCoordinateP)
{
	const auto ret = getPlayerPosition(p, tCoordinateP);
	return ret.y;
}

float getPlayerScreenPositionY(DreamPlayer* p, int tCoordinateP)
{
	float physicsPosition = getHandledPhysicsPositionReference(p->mPhysicsElement)->y;
	// On the stage's own screen (a wide one shown whole: below its band).
	float cameraPosition = getDreamMugenStageHandlerCameraPositionReference()->y + getDreamMugenStageHandlerLetterboxOffsetY();
	float animationPosition = getMugenAnimationPosition(p->mAnimationElement).y;
	float unscaledPosition = physicsPosition + animationPosition - cameraPosition;
	return transformDreamCoordinates(unscaledPosition, getDreamMugenStageHandlerCameraCoordinateP(), tCoordinateP);
}

float getPlayerPositionY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(getHandledPhysicsPositionReference(p->mPhysicsElement)->y, getDreamMugenStageHandlerCameraCoordinateP(), tCoordinateP);
}

float getPlayerVelocityX(DreamPlayer* p, int tCoordinateP)
{
	auto x = transformDreamCoordinates(getHandledPhysicsVelocityReference(p->mPhysicsElement)->x, getDreamMugenStageHandlerCameraCoordinateP(), tCoordinateP);
	if (p->mFaceDirection == FACE_DIRECTION_LEFT) x *= -1;

	return x;
}

float getPlayerVelocityY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(getHandledPhysicsVelocityReference(p->mPhysicsElement)->y, getDreamMugenStageHandlerCameraCoordinateP(), tCoordinateP);
}

int getPlayerDataLife(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mLife;
}

int getPlayerDataAttack(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mAttack;
}

float getPlayerDataAttackFactor(DreamPlayer* p)
{
	return getPlayerDataAttack(p) / 100.0f;
}

int getPlayerDataDefense(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mDefense;
}

float getPlayerDataDefenseFactor(DreamPlayer* p)
{
	return getPlayerDataDefense(p) / 100.0f;
}

int getPlayerDataLiedownTime(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mLiedownTime;
}

int getPlayerDataAirjuggle(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mAirJugglePoints;
}

int getPlayerDataSparkNo(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mSparkNo;
}

int getPlayerDataGuardSparkNo(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mGuardSparkNo;
}

int getPlayerDataKOEcho(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mKOEcho;
}

int getPlayerDataIntPersistIndex(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mIntPersistIndex;
}

int getPlayerDataFloatPersistIndex(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mFloatPersistIndex;
}

int getPlayerSizeAirBack(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mAirBackWidth, getPlayerCoordinateP(p), tCoordinateP);
}

int getPlayerSizeAirFront(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mAirFrontWidth, getPlayerCoordinateP(p), tCoordinateP);
}

int getPlayerSizeAttackDist(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mAttackDistance, getPlayerCoordinateP(p), tCoordinateP);
}

int getPlayerSizeProjectileAttackDist(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mProjectileAttackDistance, getPlayerCoordinateP(p), tCoordinateP);
}

int getPlayerSizeProjectilesDoScale(DreamPlayer* p)
{
	return p->mCustomSizeData.mDoesScaleProjectiles;
}

int getPlayerSizeShadowOffset(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mShadowOffset, getPlayerCoordinateP(p), tCoordinateP);
}

int getPlayerSizeDrawOffsetX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mDrawOffset.x, getPlayerCoordinateP(p), tCoordinateP);
}

int getPlayerSizeDrawOffsetY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mDrawOffset.y, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerVelocityAirGetHitGroundRecoverX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mAirGetHitGroundRecovery.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerVelocityAirGetHitGroundRecoverY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mAirGetHitGroundRecovery.y, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerVelocityAirGetHitAirRecoverMulX(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mVelocityData.mAirGetHitAirRecoveryMultiplier.x;
}

float getPlayerVelocityAirGetHitAirRecoverMulY(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mVelocityData.mAirGetHitAirRecoveryMultiplier.y;
}

float getPlayerVelocityAirGetHitAirRecoverAddX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mAirGetHitAirRecoveryOffset.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerVelocityAirGetHitAirRecoverAddY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mAirGetHitAirRecoveryOffset.y, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerVelocityAirGetHitAirRecoverBack(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mAirGetHitExtraXWhenHoldingBackward, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerVelocityAirGetHitAirRecoverFwd(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mAirGetHitExtraXWhenHoldingForward, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerVelocityAirGetHitAirRecoverUp(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mAirGetHitExtraYWhenHoldingUp, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerVelocityAirGetHitAirRecoverDown(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mAirGetHitExtraYWhenHoldingDown, getPlayerCoordinateP(p), tCoordinateP);
}

int getPlayerMovementAirJumpNum(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mMovementData.mAllowedAirJumpAmount;
}

void setPlayerMovementAirJumpNum(DreamPlayer* p, int tAmount)
{
	p->mHeader->mFiles.mConstants.mMovementData.mAllowedAirJumpAmount = tAmount;
}

int getPlayerMovementAirJumpHeight(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mHeader->mFiles.mConstants.mMovementData.mAirJumpMinimumHeight, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerMovementJumpChangeAnimThreshold(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mJumpChangeAnimThreshold, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerMovementAirGetHitAirRecoverYAccel(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mAirGetHitAirRecoveryVerticalAcceleration, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerStandFriction(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mMovementData.mStandFiction;
}

float getPlayerStandFrictionThreshold(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mStandFrictionThreshold, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerCrouchFriction(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mMovementData.mCrouchFriction;
}

float getPlayerCrouchFrictionThreshold(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mCrouchFrictionThreshold, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerAirGetHitGroundLevelY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mAirGetHitGroundLevelY, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerAirGetHitGroundRecoveryGroundLevelY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mAirGetHitGroundRecoveryGroundGoundLevelY, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerAirGetHitGroundRecoveryGroundYTheshold(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mAirGetHitGroundRecoveryGroundYTheshold, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerAirGetHitAirRecoveryVelocityYThreshold(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mAirGetHitAirRecoveryVelocityYThreshold, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerAirGetHitTripGroundLevelY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mAirGetHitTripGroundLevelY, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerDownBounceOffsetX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mBounceOffset.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerDownBounceOffsetY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mBounceOffset.y, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerDownVerticalBounceAcceleration(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mVerticalBounceAcceleration, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerDownBounceGroundLevel(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mBounceGroundLevel, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerLyingDownFrictionThreshold(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mLyingDownFrictionThreshold, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerVerticalAcceleration(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mMovementData.mVerticalAcceleration, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerForwardWalkVelocityX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mWalkForward.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerBackwardWalkVelocityX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mWalkBackward.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerForwardRunVelocityX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mRunForward.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerForwardRunVelocityY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mRunForward.y, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerBackwardRunVelocityX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mRunBackward.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerBackwardRunVelocityY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mRunBackward.y, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerBackwardRunJumpVelocityX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mRunJumpBackward.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerForwardRunJumpVelocityX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mRunJumpForward.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerNeutralJumpVelocityX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mJumpNeutral.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerForwardJumpVelocityX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mJumpForward.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerBackwardJumpVelocityX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mJumpBackward.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerJumpVelocityY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mJumpNeutral.y, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerNeutralAirJumpVelocityX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mAirJumpNeutral.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerForwardAirJumpVelocityX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mAirJumpForward.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerBackwardAirJumpVelocityX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mAirJumpBackward.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerAirJumpVelocityY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mHeader->mFiles.mConstants.mVelocityData.mAirJumpNeutral.y, getPlayerCoordinateP(p), tCoordinateP);
}

int isPlayerAlive(DreamPlayer* p)
{
	return p->mIsAlive;
}

int isPlayerDestroyed(DreamPlayer* p)
{
	return p->mIsDestroyed;
}

void setPlayerVelocityX(DreamPlayer* p, float x, int tCoordinateP)
{
	Velocity* vel = getHandledPhysicsVelocityReference(p->mPhysicsElement);
	float fx = transformDreamCoordinates(x, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());
	if (p->mFaceDirection == FACE_DIRECTION_LEFT) fx *= -1;
	vel->x = fx;
}

void setPlayerVelocityY(DreamPlayer* p, float y, int tCoordinateP)
{
	Velocity* vel = getHandledPhysicsVelocityReference(p->mPhysicsElement);
	vel->y = transformDreamCoordinates(y, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());
}

void multiplyPlayerVelocityX(DreamPlayer* p, float x)
{
	Velocity* vel = getHandledPhysicsVelocityReference(p->mPhysicsElement);
	vel->x *= x;
}

void multiplyPlayerVelocityY(DreamPlayer* p, float y)
{
	Velocity* vel = getHandledPhysicsVelocityReference(p->mPhysicsElement);
	vel->y *= y;
}

void addPlayerVelocityX(DreamPlayer* p, float x, int tCoordinateP)
{
	if (isPlayerPaused(p)) return;

	Velocity* vel = getHandledPhysicsVelocityReference(p->mPhysicsElement);
	float fx = transformDreamCoordinates(x, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());
	if (p->mFaceDirection == FACE_DIRECTION_LEFT) fx *= -1;
	vel->x += fx;
}

void addPlayerVelocityY(DreamPlayer* p, float y, int tCoordinateP)
{
	if (isPlayerPaused(p)) return;

	Velocity* vel = getHandledPhysicsVelocityReference(p->mPhysicsElement);
	vel->y += transformDreamCoordinates(y, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());
}

void setPlayerPosition(DreamPlayer* p, const Position2D& tPosition, int tCoordinateP)
{
	setPlayerPositionX(p, tPosition.x, tCoordinateP);
	setPlayerPositionY(p, tPosition.y, tCoordinateP);
}

void setPlayerPositionX(DreamPlayer* p, float x, int tCoordinateP)
{
	Position* pos = getHandledPhysicsPositionReference(p->mPhysicsElement);
	pos->x = transformDreamCoordinates(x, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());
}

void setPlayerPositionY(DreamPlayer* p, float y, int tCoordinateP)
{
	Position* pos = getHandledPhysicsPositionReference(p->mPhysicsElement);
	pos->y = transformDreamCoordinates(y, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());
}

void addPlayerPositionX(DreamPlayer* p, float x, int tCoordinateP)
{
	if (isPlayerPaused(p)) return;

	Position* pos = getHandledPhysicsPositionReference(p->mPhysicsElement);
	float fx = transformDreamCoordinates(x, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());
	if (p->mFaceDirection == FACE_DIRECTION_LEFT) fx *= -1;
	pos->x += fx;
}

void addPlayerPositionY(DreamPlayer* p, float y, int tCoordinateP)
{
	if (isPlayerPaused(p)) return;

	Position* pos = getHandledPhysicsPositionReference(p->mPhysicsElement);
	pos->y += transformDreamCoordinates(y, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());;
}

void setPlayerPositionBasedOnScreenCenterX(DreamPlayer* p, float x, int tCoordinateP) {
	const auto pos = getDreamStageCenterOfScreenBasedOnPlayer(tCoordinateP);
	float nx = x + pos.x;
	setPlayerPositionX(p, nx, tCoordinateP);
}

// A helper shares its player's commands; the computer's random ones are
// not its own (see isDreamCommandActiveFromInput). Nor are the computer's
// buttons: in MUGEN the computer presses its own at random for each helper
// with keyctrl, so they seldom match its player's. Old characters tell the
// computer from a person that way (2002 Rugal's helper 5999: the player
// pressing x with the helper not means the computer, var(1) = 1, his AI
// on); with the player's buttons shared, the helper always matched and his
// AI never came on (pruebas 103 to 117).
static int isPlayerHelperOfComputer(DreamPlayer* p) {
	return isPlayerHelper(p) && getRootPlayer(p->mRootID)->mAILevel;
}

int isPlayerCommandActive(DreamPlayer* p, const char * tCommandName)
{
	if (isPlayerHelperOfComputer(p)) return 0;
	if (isPlayerHelper(p)) return isDreamCommandActiveFromInput(p->mCommandID, tCommandName);
	return isDreamCommandActive(p->mCommandID, tCommandName);
}

int isPlayerCommandActiveWithLookup(DreamPlayer* p, int tCommandLookupIndex)
{
	if (isPlayerHelperOfComputer(p)) return 0;
	if (isPlayerHelper(p)) return isDreamCommandActiveFromInputByLookupIndex(p->mCommandID, tCommandLookupIndex);
	return isDreamCommandActiveByLookupIndex(p->mCommandID, tCommandLookupIndex);
}



int hasPlayerState(DreamPlayer* p, int mNewState)
{
	return hasDreamHandledStateMachineState(p->mRegisteredStateMachine, mNewState);
}

int hasPlayerStateSelf(DreamPlayer* p, int mNewState)
{
	return hasDreamHandledStateMachineStateSelf(p->mRegisteredStateMachine, mNewState);
}

void changePlayerState(DreamPlayer* p, int mNewState)
{
	setProfilingSectionMarkerCurrentFunction();
	if (getPlayerControl(p) && !isInOwnStateMachine(p->mRegisteredStateMachine)) {
		changeDreamHandledStateMachineStateToOwnStateMachineWithoutChangingState(p->mRegisteredStateMachine);
	}

	// A state the player does not have is still gone into (without
	// controllers), as in MUGEN: see applyRegisteredStateMachineStateChange.
	changeDreamHandledStateMachineState(p->mRegisteredStateMachine, mNewState);
	updateDreamSingleStateMachineByID(p->mRegisteredStateMachine, 0);
}

// A new helper's first state: run with the others this tick, after them
// (as MUGEN and Ikemen do), not at once in its maker's turn. New Kyouki's
// helpers, which make helpers too, made his attacking helper before he
// could: its parent his other helper, its "parent,stateno" never his.
void changeNewHelperState(DreamPlayer* p, int mNewState)
{
	changeDreamHandledStateMachineState(p->mRegisteredStateMachine, mNewState);
}

void changePlayerStateToSelf(DreamPlayer* p, int mNewState)
{
	changeDreamHandledStateMachineStateToOwnStateMachineWithoutChangingState(p->mRegisteredStateMachine);
	changePlayerState(p, mNewState);
}

void changePlayerStateToOtherPlayerStateMachine(DreamPlayer* p, DreamPlayer * tOtherPlayer, int mNewState)
{
	changeDreamHandledStateMachineStateToOtherPlayerStateMachine(p->mRegisteredStateMachine, tOtherPlayer->mRegisteredStateMachine, mNewState);
	updateDreamSingleStateMachineByID(p->mRegisteredStateMachine, 0);
}

void changePlayerStateToOtherPlayerStateMachineBeforeImmediatelyEvaluatingIt(DreamPlayer* p, DreamPlayer * tOtherPlayer, int mNewState)
{
	changeDreamHandledStateMachineStateToOtherPlayerStateMachine(p->mRegisteredStateMachine, tOtherPlayer->mRegisteredStateMachine, mNewState);
}

void changePlayerStateBeforeImmediatelyEvaluatingIt(DreamPlayer* p, int mNewState)
{
	if (getPlayerControl(p) && !isInOwnStateMachine(p->mRegisteredStateMachine)) {
		changeDreamHandledStateMachineStateToOwnStateMachineWithoutChangingState(p->mRegisteredStateMachine);
	}

	// A state the player does not have is still gone into (without
	// controllers), as in MUGEN: see applyRegisteredStateMachineStateChange.
	changeDreamHandledStateMachineState(p->mRegisteredStateMachine, mNewState);

}

void changePlayerStateToSelfBeforeImmediatelyEvaluatingIt(DreamPlayer* p, int tNewState)
{
	changeDreamHandledStateMachineStateToOwnStateMachine(p->mRegisteredStateMachine, tNewState);
}

void changePlayerStateIfDifferent(DreamPlayer* p, int tNewState)
{
	if(getPlayerState(p) == tNewState) return;
	changePlayerState(p, tNewState);
}

void setPlayerStatemachineToUpdateAgain(DreamPlayer* p)
{
	setDreamSingleStateMachineToUpdateAgainByID(p->mRegisteredStateMachine);
}

void changePlayerAnimation(DreamPlayer* p, int tNewAnimation)
{
	changePlayerAnimationWithStartStep(p, tNewAnimation, 1);
}

void changePlayerAnimationWithStartStep(DreamPlayer* p, int tNewAnimation, int tStartStep)
{
	p->mActiveAnimations = &p->mHeader->mFiles.mAnimations;
	if (!hasMugenAnimation(&p->mHeader->mFiles.mAnimations, tNewAnimation)) {
		logWarningFormat("Unable to find animation %d for player %d %d. Ignoring.", tNewAnimation, p->mRootID, p->mID);
		return;
	}
	MugenAnimation* newAnimation = getMugenAnimation(&p->mHeader->mFiles.mAnimations, tNewAnimation);
	changeMugenAnimationWithStartStep(p->mAnimationElement, newAnimation, tStartStep);
	changeMugenAnimationWithStartStep(p->mShadow.mAnimationElement, newAnimation, tStartStep);
	changeMugenAnimationWithStartStep(p->mReflection.mAnimationElement, newAnimation, tStartStep);

	setMugenAnimationCoordinateSystemScale(p->mAnimationElement, Vector2D(1.0, 1.0));
	setMugenAnimationCoordinateSystemScale(p->mShadow.mAnimationElement, Vector2D(1.0, 1.0));
	setMugenAnimationCoordinateSystemScale(p->mReflection.mAnimationElement, Vector2D(1.0, 1.0));
}

void changePlayerAnimationToPlayer2AnimationWithStartStep(DreamPlayer* p, int tNewAnimation, int tStartStep)
{
	if (isInOwnStateMachine(p->mRegisteredStateMachine)) {
		changePlayerAnimationWithStartStep(p, tNewAnimation, tStartStep);
		return;
	}

	DreamPlayer* otherPlayer = getPlayerOtherPlayer(p);
	p->mActiveAnimations = &otherPlayer->mHeader->mFiles.mAnimations;
	if (!hasMugenAnimation(&otherPlayer->mHeader->mFiles.mAnimations, tNewAnimation)) {
		logWarningFormat("Unable to find animation %d for player %d %d from other player2. Ignoring.", tNewAnimation, p->mRootID, p->mID);
		return;
	}
	MugenAnimation* newAnimation = getMugenAnimation(&otherPlayer->mHeader->mFiles.mAnimations, tNewAnimation);
	changeMugenAnimationWithStartStep(p->mAnimationElement, newAnimation, tStartStep);
	changeMugenAnimationWithStartStep(p->mShadow.mAnimationElement, newAnimation, tStartStep);
	changeMugenAnimationWithStartStep(p->mReflection.mAnimationElement, newAnimation, tStartStep);

	const auto playerCoordinateSystemScale = (getPlayerCoordinateP(p) / float(getPlayerCoordinateP(otherPlayer))) * Vector2D(getPlayerScaleX(otherPlayer) / getPlayerScaleX(p), getPlayerScaleY(otherPlayer) / getPlayerScaleY(p));
	setMugenAnimationCoordinateSystemScale(p->mAnimationElement, playerCoordinateSystemScale);
	setMugenAnimationCoordinateSystemScale(p->mShadow.mAnimationElement, playerCoordinateSystemScale);
	setMugenAnimationCoordinateSystemScale(p->mReflection.mAnimationElement, playerCoordinateSystemScale);
}

void setPlayerAnimationFinishedCallback(DreamPlayer* p, void(*tFunc)(void *), void * tCaller)
{
	setMugenAnimationCallback(p->mAnimationElement, tFunc, tCaller);
}

int isPlayerStartingAnimationElementWithID(DreamPlayer* p, int tStepID)
{
	return isStartingMugenAnimationElementWithID(p->mAnimationElement, tStepID);
}

int getPlayerTimeFromAnimationElement(DreamPlayer* p, int tStep)
{
	return getTimeFromMugenAnimationElement(p->mAnimationElement, tStep);
}

int getPlayerAnimationElementFromTimeOffset(DreamPlayer* p, int tTime)
{
	return getMugenAnimationElementFromTimeOffset(p->mAnimationElement, tTime);
}

int isPlayerAnimationTimeOffsetInAnimation(DreamPlayer* p, int tTime) {
	
	return isMugenAnimationTimeOffsetInAnimation(p->mAnimationElement, tTime);
}

int getPlayerAnimationTimeWhenStepStarts(DreamPlayer* p, int tStep) {
	return getMugenAnimationTimeWhenStepStarts(p->mAnimationElement, tStep);
}

// The priorities from -10 to 10 as always; past them in order still (MUGEN
// and Ikemen do not cut them), squeezed so as to stay between the stage's
// layers: Onslaught's head (-51) and body (-53), both cut to -10, the body
// made later drawn over the head.
static float getSpritePriorityOffset(int tPriority)
{
	if (tPriority >= SPRITE_PRIORITY_MIN && tPriority <= SPRITE_PRIORITY_MAX) return tPriority * PLAYER_Z_PRIORITY_DELTA;
	const float past = (float)(std::abs(tPriority) - SPRITE_PRIORITY_MAX);
	const float offset = SPRITE_PRIORITY_MAX * PLAYER_Z_PRIORITY_DELTA + 5.0f * past / (past + 100.0f);
	return tPriority < 0 ? -offset : offset;
}

float calculateSpriteZFromSpritePriority(int tPriority, int tRootID, int tIsExplod)
{
	return (float)(PLAYER_Z + getSpritePriorityOffset(tPriority) + tRootID * PLAYER_Z_PLAYER_2_OFFSET - tIsExplod * EXPLOD_SPRITE_Z_OFFSET);
}

void setPlayerSpritePriority(DreamPlayer* p, int tPriority)
{
	Position pos = getMugenAnimationPosition(p->mAnimationElement);
	pos.z = calculateSpriteZFromSpritePriority(tPriority, p->mRootID, 0);
	setMugenAnimationPosition(p->mAnimationElement, pos);
}

void setPlayerNoWalkFlag(DreamPlayer* p)
{
	p->mNoWalkFlag = 1;
}

void setPlayerNoAutoTurnFlag(DreamPlayer* p)
{
	p->mNoAutoTurnFlag = 1;
}

void setPlayerInvisibleFlag(DreamPlayer* p)
{
	setMugenAnimationInvisibleForOneFrame(p->mAnimationElement); 
	setMugenAnimationInvisibleForOneFrame(p->mShadow.mAnimationElement);
	setMugenAnimationInvisibleForOneFrame(p->mReflection.mAnimationElement);
	p->mInvisibilityFlag = 1;
}

static void setPlayerAndHelpersInvisibleForOneFrameCB(void* /*tCaller*/, void* tData) {
	DreamPlayer* p = (DreamPlayer*)tData;
	if (p->mIsDestroyed) return;
	setPlayerInvisibleFlag(p);
	list_map(&p->mHelpers, setPlayerAndHelpersInvisibleForOneFrameCB, NULL);
}

void setAllPlayersInvisibleForOneFrame()
{
	for (int i = 0; i < 2; i++) setPlayerAndHelpersInvisibleForOneFrameCB(NULL, getRootPlayer(i));
}

void setPlayerNoLandFlag(DreamPlayer* p)
{
	p->mNoLandFlag = 1;
}

void setPlayerNoShadow(DreamPlayer* p)
{
	setMugenAnimationInvisibleForOneFrame(p->mShadow.mAnimationElement);
}

void setAllPlayersNoShadow()
{
	setPlayerNoShadow(getRootPlayer(0));
	setPlayerNoShadow(getRootPlayer(1));
}

void setPlayerPushDisabledFlag(DreamPlayer* p, int tIsDisabled)
{
	p->mPushDisabledFlag = tIsDisabled;
}

void setPlayerNoJuggleCheckFlag(DreamPlayer* p)
{
	p->mNoJuggleCheckFlag = 1;
}

void setPlayerIntroFlag(DreamPlayer* p)
{
	p->mIntroFlag = 1;
}

void setPlayerNoAirGuardFlag(DreamPlayer* p)
{
	p->mNoAirGuardFlag = 1;
}

void setPlayerNoCrouchGuardFlag(DreamPlayer* p)
{
	p->mNoCrouchGuardFlag = 1;

}

void setPlayerNoStandGuardFlag(DreamPlayer* p)
{
	p->mNoStandGuardFlag = 1;
}

void setPlayerNoKOSoundFlag(DreamPlayer* p)
{
	p->mNoKOSoundFlag = 1;
}

void setPlayerNoKOSlowdownFlag(DreamPlayer* p)
{
	p->mNoKOSlowdownFlag = 1;
}

void setPlayerUnguardableFlag(DreamPlayer* p)
{
	p->mUnguardableFlag = 1;
}

int getPlayerNoKOSlowdownFlag(DreamPlayer* p)
{
	return p->mNoKOSlowdownFlag;
}

int getPlayerUnguardableFlag(DreamPlayer* p)
{
	return p->mUnguardableFlag;
}

int isPlayerInIntro(DreamPlayer* p)
{
	int ret = p->mIntroFlag;
	p->mIntroFlag = 0;
	return ret;
}

int doesPlayerHaveAnimation(DreamPlayer* p, int tAnimation)
{
	return hasMugenAnimation(p->mActiveAnimations, tAnimation);
}

int doesPlayerHaveAnimationHimself(DreamPlayer* p, int tAnimation)
{
	return hasMugenAnimation(&p->mHeader->mFiles.mAnimations, tAnimation);
}

int isPlayerHitShakeOver(DreamPlayer* p)
{
	return !p->mIsHitShakeActive;
}

// The hit's time as it was chosen when it landed (see setPlayerHit): by the
// state type it hit (not the one at the end of the shake), down.hittime
// lying down, air.hittime for a ground hit sending up.
static int getPlayerHitOverDuration(DreamPlayer* p) {
	return p->mGetHitVarHitTime;
}

// Mugen applies the get-hit velocities from the common get-hit states via HitVelSet. A HitOverride or a p2stateno sends the player into a custom state instead, where nothing does that, so the velocities have to stay untouched.
static int isPlayerInCustomStateFromHit(DreamPlayer* p) {
	return p->mIsHitOverridden || (getActiveHitDataPlayer2StateNumber(p) != -1);
}

void setPlayerHitShakeOver(DreamPlayer* p) {
	p->mIsHitShakeActive = 0;

	const auto hitDuration = getPlayerHitOverDuration(p);

	// The hit's velocity is not given here: as in MUGEN (and Ikemen), only
	// by the get-hit states' HitVelSet (common1's 5001, 5030...). Given as
	// the shake ended, before the states, the others saw it a tick early.

	p->mIsHitOverWaitActive = 1;
	p->mHitOverNow = 0;
	p->mHitOverDuration = hitDuration;
}

int isPlayerHitOver(DreamPlayer* p)
{
	return p->mIsHitOver;
}

void setPlayerHitOver(DreamPlayer* p) {
	setActiveHitDataInactive(p);
	setPlayerSuperDefenseMultiplier(p, 1.0);
	p->mIsHitOverWaitActive = 0;
	p->mIsHitOver = 1;
}

// gethitvar(hittime): the time left before HitOver (counting down after
// the shake), -1 once over. It was the shake's time left.
int getPlayerHitTime(DreamPlayer* p)
{
	if (p->mIsHitShakeActive) return p->mGetHitVarHitTime;
	if (p->mIsHitOverWaitActive) return p->mHitOverDuration - p->mHitOverNow;
	return -1;
}

float getPlayerHitVelocityX(DreamPlayer* p, int tCoordinateP)
{
	if (isPlayerHitOver(p)) return 0.0;
	return -getPlayerVelocityX(p, tCoordinateP);	
}

float getPlayerHitVelocityY(DreamPlayer* p, int tCoordinateP)
{
	if (isPlayerHitOver(p)) return 0.0;
	return -getPlayerVelocityY(p, tCoordinateP);
}

int isPlayerFalling(DreamPlayer* p) {
	return p->mIsFalling;
}

int canPlayerRecoverFromFalling(DreamPlayer* p)
{
	return isPlayerFalling(p) && p->mCanRecoverFromFall && p->mRecoverTimeSinceHitPause >= p->mRecoverTime;
}

int getPlayerSlideTime(DreamPlayer* p)
{
	return p->mGetHitVarSlideTime;
}
 
float getPlayerDefenseMultiplier(DreamPlayer* p)
{
	return p->mDefenseMultiplier * p->mSuperDefenseMultiplier * p->mFallDefenseMultiplier * getPlayerDataDefenseFactor(p);
}

float getInvertedPlayerDefenseMultiplier(DreamPlayer* p)
{
	return 1.0f / getPlayerDefenseMultiplier(p);
}

void setPlayerDefenseMultiplier(DreamPlayer* p, float tValue)
{
	p->mDefenseMultiplier = tValue;
}

void setPlayerSuperDefenseMultiplier(DreamPlayer* p, float tValue)
{
	p->mSuperDefenseMultiplier = tValue;
}

void setPlayerPositionFrozen(DreamPlayer* p)
{
	p->mIsFrozen = 1;
	p->mFreezePosition = *getHandledPhysicsPositionReference(p->mPhysicsElement);
}

void setPlayerPositionUnfrozen(DreamPlayer* p)
{
	p->mIsFrozen = 0;
}

MugenSpriteFile * getPlayerSprites(DreamPlayer* p)
{
	return &p->mHeader->mFiles.mSprites;
}

MugenAnimations * getPlayerAnimations(DreamPlayer* p)
{
	return &p->mHeader->mFiles.mAnimations;
}

MugenAnimation * getPlayerAnimation(DreamPlayer* p, int tNumber)
{
	return getMugenAnimation(&p->mHeader->mFiles.mAnimations, tNumber);
}

MugenSounds * getPlayerSounds(DreamPlayer* p)
{
	return &p->mHeader->mFiles.mSounds;
}

void setCustomPlayerDisplayName(int i, const std::string& tName)
{
	auto header = &gPlayerDefinition.mPlayerHeader[i];
	strcpy(header->mCustomOverrides.mDisplayName, tName.c_str());
	header->mCustomOverrides.mHasCustomDisplayName = 1;
}

int getPlayerCoordinateP(DreamPlayer* p)
{
	return p->mHeader->mConstants.mLocalCoordinates.x;
}

char * getPlayerDisplayName(DreamPlayer* p)
{
	return p->mHeader->mCustomOverrides.mHasCustomDisplayName ? p->mHeader->mCustomOverrides.mDisplayName : p->mHeader->mConstants.mDisplayName;
}

char * getPlayerName(DreamPlayer* p)
{
	return p->mHeader->mConstants.mName;
}

char * getPlayerAuthorName(DreamPlayer* p)
{
	return p->mHeader->mConstants.mAuthor;
}

int isPlayerPaused(DreamPlayer* p)
{
	return p->mIsHitPaused || (getPlayerSpeed(p) == 0);
}

int isPlayerHitPaused(DreamPlayer* p)
{
	return p->mIsHitPaused;
}

static void pausePlayer(DreamPlayer* p) {
	if (isPlayerPaused(p)) return;

	pauseHandledPhysics(p->mPhysicsElement);
	pauseMugenAnimation(p->mAnimationElement);
	pauseMugenAnimation(p->mShadow.mAnimationElement);
	pauseMugenAnimation(p->mReflection.mAnimationElement);
}

static void forceUnpausePlayer(DreamPlayer* p) {
	resumeHandledPhysics(p->mPhysicsElement);
	unpauseMugenAnimation(p->mAnimationElement);
	unpauseMugenAnimation(p->mShadow.mAnimationElement);
	unpauseMugenAnimation(p->mReflection.mAnimationElement);
	p->mIsHitPaused = 0;
	p->mIsHitPauseOnlyShake = 0;
}

static void unpausePlayer(DreamPlayer* p) {
	if (isPlayerPaused(p)) return;
	forceUnpausePlayer(p);
}

// Its .def's mugenversion is 1.x (1.0, 1.1), not an older one (04,14,2002).
static int isPlayerMugenVersionOne(DreamPlayer* p) {
	const char* v = p->mHeader->mConstants.mMugenVersion;
	while (*v == ' ' || *v == '\t') v++;
	return atoi(v) == 1;
}

void setPlayerHitPaused(DreamPlayer* p, int tDuration)
{
	if (isPlayerProjectile(p)) return;
	pausePlayer(p);

	p->mIsHitPaused = 1;
	p->mIsHitPauseOnlyShake = 0;
	p->mHitPauseNow = 0;
	p->mHitPauseDuration = tDuration;
	p->mHitPauseCountedGameTime = -1;
}

// The one who made a hit: for a character of an older MUGEN (WinMUGEN's
// "mugenversion = 04,14,2002"), the tick it hit counts as one of its pause,
// as MUGEN 1.1 does (Ikemen's hpFix the other way round): Kung Fu Man's 210,
// pausetime 12, his states frozen 11 ticks; Mileena's ("1.0"), pausetime 10,
// frozen 10. The hits come before the states, in
// the tick after the one that made them, each player's pause counted then
// already or not.
static void setPlayerAttackerHitPaused(DreamPlayer* p, int tDuration)
{
	if (isPlayerMugenVersionOne(p)) {
		setPlayerHitPaused(p, tDuration);
		return;
	}
	if (tDuration <= 1) return;
	setPlayerHitPaused(p, tDuration);
	p->mHitPauseNow = 1;
	p->mHitPauseCountedGameTime = getDreamGameTime();
}

// The one hit freezes in place (hit shake). As in MUGEN and Ikemen, its
// states keep running meanwhile (common1's 5000 freezes its own animation
// with "ChangeAnim value = anim" while Time > 0): only its animation and
// movement wait. New Kyouki's siren super moves its target into a state
// that makes it unhittable each tick; frozen, it was hit again every tick.
static void setPlayerHitShakePaused(DreamPlayer* p, int tDuration)
{
	const auto wasPausedFully = p->mIsHitPaused && !p->mIsHitPauseOnlyShake;
	setPlayerHitPaused(p, tDuration);
	p->mIsHitPauseOnlyShake = !wasPausedFully;
}

int isPlayerStateMachineHitPaused(DreamPlayer* p)
{
	return p->mIsHitPaused && !p->mIsHitPauseOnlyShake;
}

void setPlayerUnHitPaused(DreamPlayer* p)
{
	p->mIsHitPaused = 0;
	p->mIsHitPauseOnlyShake = 0;

	unpausePlayer(p);
}

// AssertSpecial NoKO, as in MUGEN: for everyone, while asserted (this
// tick or the one before, whichever order the states and this run in), a
// character at life 0 is not KOed; KOed once it is not asserted anymore.
// Onslaught asserts it in his first form: at 0 he turns into the second,
// his life back. Without it he was KOed there, and stayed so in the second.
static int gNoKOGameTime = -100;

void setDreamNoKOFlag() {
	gNoKOGameTime = getDreamGameTime();
}

// No one is KOed before the fight starts (the round's intro): Onslaught's
// second form starts the round at life 0 until his intro gives it back.
// KOed then, he could not come back: in MUGEN he does. One still at 0 when
// the fight starts is KOed then.
static int isDreamKOPossible() {
	return getDreamRoundStateNumber() >= 2;
}

int isDreamNoKOActive() {
	const int now = getDreamGameTime();
	return now >= gNoKOGameTime && now - gNoKOGameTime <= 1;
}

static void setPlayerDead(DreamPlayer* p) {
	// In training the characters cannot be KOed; helpers can (in MUGEN a
	// helper at life 0 is !Alive, which New Kyouki's helpers rely on).
	if (gPlayerDefinition.mIsInTrainingMode && !isPlayerHelper(p)) return;
	if (!p->mIsAlive) return;

	p->mIsAlive = 0;
	
	if (!p->mNoKOSoundFlag) {
		tryPlayMugenSoundAdvanced(&p->mHeader->mFiles.mSounds, 11, 0, getPlayerMidiVolumeForPrism(p));
	}
	// KOed while being hit in another player's state (a hyper holding him):
	// left in it, as in MUGEN and Ikemen (actionFinish). New Kyouki's 8904
	// puts his opponent, at life 0, into his state 5175 (where it lies).
	if (p->mRegisteredStateMachine->mIsUsingTemporaryOtherStateMachine && getPlayerStateMoveType(p) == MUGEN_STATE_MOVE_TYPE_BEING_HIT) {
		return;
	}
	// Being hit, it stays in its hit states (the hit made it fall, see
	// applyPlayerKOHitBehavior); KOed some other way (LifeAdd), a player
	// falls from where it is, in 5030 (as Ikemen; helpers stay as they are).
	if (getPlayerStateMoveType(p) == MUGEN_STATE_MOVE_TYPE_BEING_HIT || isPlayerHelper(p)) return;
	p->mIsFalling = 1;
	changePlayerStateToSelf(p, 5030);
}

float getPlayerDeathVelAddY(DreamPlayer* p, int tCoordinateP)
{
	const auto activeVelocity = getActiveHitDataVelocityY(p);
	const auto offsetPlayerSpace = transformDreamCoordinates(-6.0, 320, getPlayerCoordinateP(p));
	if (activeVelocity >= offsetPlayerSpace) {
		return transformDreamCoordinates(offsetPlayerSpace - activeVelocity, getPlayerCoordinateP(p), tCoordinateP);
	}
	else {
		return transformDreamCoordinates(-2.0, 320, tCoordinateP);
	}
}

static int clampLifeChange(double tValue)
{
	if (tValue != tValue) return 0;
	if (tValue > 2147483647.0) return 2147483647;
	if (tValue < -2147483647.0) return -2147483647;
	return int(tValue);
}

// A life change scaled by attack and defense, as MUGEN (and Ikemen) do it:
// rounded, and a loss of less than one point is still one (New Kyouki's
// attack is 40: a 4-point hit took 1 instead of 2, a 1-point hit none).
static int scaleLifeChange(int tValue, double tMultiplier)
{
	if (!tValue) return 0;
	double scaled = tValue * tMultiplier;
	if (scaled < 0 && scaled > -1) scaled = -1;
	return clampLifeChange(scaled < 0 ? -floor(-scaled + 0.5) : floor(scaled + 0.5));
}

static void addPlayerDamageFromRoot(DreamPlayer* p, int tDamagingRootID, int tDamage, int tIsGuardKO);

void addPlayerDamage(DreamPlayer* p, DreamPlayer* tDamagingPlayer, int tDamage)
{
	addPlayerDamageFromRoot(p, tDamagingPlayer->mRootID, tDamage, isPlayerGuarding(p) || p->mIsTakingGuardKOHit);
}

// A hit's damage, once its states have run (see setPlayerHit).
static void applyPlayerPendingHitDamage(DreamPlayer* p) {
	if (!p->mPendingHitDamage && !p->mIsPendingHitDamageGuardKO) return;
	const int damage = p->mPendingHitDamage;
	const int isGuardKO = p->mIsPendingHitDamageGuardKO;
	p->mPendingHitDamage = 0;
	p->mIsPendingHitDamageGuardKO = 0;
	addPlayerDamageFromRoot(p, p->mPendingHitDamageRootID, damage, isGuardKO);
}

static void addPlayerDamageFromRoot(DreamPlayer* p, int tDamagingRootID, int tDamage, int tIsGuardKO)
{
	long long newLife = (long long)p->mLife - (long long)tDamage;
	if (newLife > 2147483647LL) newLife = 2147483647LL;
	if (newLife < -2147483647LL) newLife = -2147483647LL;
	p->mLife = int(newLife);
	// In training the characters keep at least 1 life, as in MUGEN: still
	// Alive with life 1 (not 0), New Kyouki's 8904 lets his opponent go
	// from its state 5175 (stuck there at 0, it slid away for good).
	if (gPlayerDefinition.mIsInTrainingMode && !isPlayerHelper(p) && !isPlayerProjectile(p) && p->mLife < 1) {
		p->mLife = 1;
	}
	if (p->mLife <= 0) {
		p->mCheeseWinFlag = tIsGuardKO;
		p->mSuicideWinFlag = (p->mRootID == tDamagingRootID);
		// A helper is KOed at once (New Kyouki's rely on it); a player at the
		// start of its next update, as in MUGEN and Ikemen, where it happens
		// after every character has acted: until then it is still Alive
		// (New Kyouki's 8904 checks enemy, alive = 1 after taking his
		// opponent's last life, to hold him in its state 5175).
		if (isPlayerHelper(p)) setPlayerDead(p);
		p->mLife = 0;
	}
	p->mLife = min(p->mLife, getPlayerLifeMax(p));

	if (!isPlayerHelper(p) && !isPlayerProjectile(p)) {
		float perc = p->mLife / (float)p->mHeader->mFiles.mConstants.mHeader.mLife;
		setDreamLifeBarPercentage(p, perc);
	}

}

int getPlayerTargetAmount(DreamPlayer* p)
{
	return getPlayerTargetAmountWithID(p, -1);
}

int getPlayerTargetAmountWithID(DreamPlayer* p, int tID)
{
	int amount = 0;
	for (const auto& targetPair : p->mActiveTargets) {
		if (!isPlayer(targetPair.second)) continue;
		if (tID == -1 || tID == targetPair.first) {
			amount++;
		}
	}
	return amount;
}

DreamPlayer* getPlayerTargetWithID(DreamPlayer* p, int tID)
{
	DreamPlayer* returnPlayer = NULL;
	for (const auto& targetPair : p->mActiveTargets) {
		if (!isPlayer(targetPair.second)) continue;
		if (tID == -1 || tID == targetPair.first) {
			returnPlayer = targetPair.second;
		}
	}
	return returnPlayer;
}

void dropPlayerTargets(DreamPlayer* p, int tExcludeID, int tIsKeepingOneAtMost)
{
	auto it = p->mActiveTargets.begin();
	while (it != p->mActiveTargets.end()) {
		auto current = it;
		it++;
		if (tExcludeID == -1 || tExcludeID != current->first) {
			p->mActiveTargets.erase(current);
		}
	}

	while (tIsKeepingOneAtMost && p->mActiveTargets.size() > 1) {
		p->mActiveTargets.erase(p->mActiveTargets.begin());
	}
}

DreamPlayer* getPlayerByIndex(int i) {
	i = min(i, list_size(&gPlayerDefinition.mAllPlayers) - 1);
	DreamPlayer* p = (DreamPlayer*)list_get_by_ordered_index(&gPlayerDefinition.mAllPlayers, i);
	return p;
}

int getTotalPlayerAmount()
{
	return list_size(&gPlayerDefinition.mAllPlayers);
}

int getPlayerHelperAmount(DreamPlayer* p)
{
	return getPlayerHelperAmountWithID(p, -1);
}

typedef struct {
	int mSearchID;
	int mFoundAmount;
} PlayerHelperCountCaller;

static void countHelperByIDCB(void* tCaller, void* tData) {
	PlayerHelperCountCaller* caller = (PlayerHelperCountCaller*)tCaller;
	DreamPlayer* helper = (DreamPlayer*)tData;
	// One destroyed (gone at the end of the tick, or a round's start) is
	// not counted, as in Ikemen: Apocalypse, his head and arms still
	// counted when round 2 began, never made them again then.
	if (helper->mIsDestroyed) return;

	if (helper->mID == caller->mSearchID || caller->mSearchID <= 0) {
		caller->mFoundAmount++;
	}

	list_map(&helper->mHelpers, countHelperByIDCB, caller);
}

int getPlayerHelperAmountWithID(DreamPlayer* p, int tID)
{
	auto root = getPlayerRoot(p);

	PlayerHelperCountCaller caller;
	caller.mFoundAmount = 0;
	caller.mSearchID = tID;
	list_map(&root->mHelpers, countHelperByIDCB, &caller);

	return caller.mFoundAmount;
}

typedef struct {
	DreamPlayer* mFoundHelper;
	int mSearchID;

} PlayerHelperFindCaller;

static void findHelperByIDCB(void* tCaller, void* tData) {
	PlayerHelperFindCaller* caller = (PlayerHelperFindCaller*)tCaller;
	DreamPlayer* helper = (DreamPlayer*)tData;
	if (helper->mIsDestroyed) return;

	if (helper->mID == caller->mSearchID) {
		caller->mFoundHelper = helper;
	}

	list_map(&helper->mHelpers, findHelperByIDCB, caller);
}

DreamPlayer * getPlayerHelperOrNullIfNonexistant(DreamPlayer* p, int tID)
{
	auto root = getPlayerRoot(p);

	PlayerHelperFindCaller caller;
	caller.mFoundHelper = NULL;
	caller.mSearchID = tID;
	list_map(&root->mHelpers, findHelperByIDCB, &caller);

	return caller.mFoundHelper;
}

int getPlayerProjectileAmount(DreamPlayer* p)
{
	return int_map_size(&p->mProjectiles);
}

typedef struct {
	int mAmount;
	int mSearchID;
} ProjectileSearchCaller;

static void playerProjectileSearchCB(void* tCaller, void* tData) {
	DreamPlayer* projectile = (DreamPlayer*)tData;
	ProjectileSearchCaller* caller = (ProjectileSearchCaller*)tCaller;

	int id = getProjectileID(projectile);
	if (id == caller->mSearchID) {
		caller->mAmount++;
	}
}

int getPlayerProjectileAmountWithID(DreamPlayer* p, int tID)
{
	DreamPlayer* root = p->mRoot;
	ProjectileSearchCaller caller;
	caller.mAmount = 0;
	caller.mSearchID = tID;
	int_map_map(&root->mProjectiles, playerProjectileSearchCB, &caller);
	return caller.mAmount;
}

int getPlayerProjectileTimeSinceCancel(DreamPlayer* p, int tID)
{
	if (!p->mHasLastContactProjectile || !p->mLastContactProjectileWasCanceled) return -1;
	if (tID > 0 && tID != p->mLastContactProjectileID) return -1;
	return p->mLastContactProjectileTime;
}

int getPlayerProjectileTimeSinceContact(DreamPlayer* p, int tID)
{
	if (!p->mHasLastContactProjectile) return -1;
	if (tID > 0 && tID != p->mLastContactProjectileID) return -1;
	return p->mLastContactProjectileTime;
}

int getPlayerProjectileTimeSinceGuarded(DreamPlayer* p, int tID)
{
	if (!p->mHasLastContactProjectile || !p->mLastContactProjectileWasGuarded) return -1;
	if (tID > 0 && tID != p->mLastContactProjectileID) return -1;
	return p->mLastContactProjectileTime;
}

int getPlayerProjectileTimeSinceHit(DreamPlayer* p, int tID)
{
	if (!p->mHasLastContactProjectile || !p->mLastContactProjectileWasHit) return -1;
	if (tID > 0 && tID != p->mLastContactProjectileID) return -1;
	return p->mLastContactProjectileTime;
}

int getPlayerProjectileHit(DreamPlayer* p, int tID)
{
	return getPlayerProjectileTimeSinceHit(p, tID);
}

int getPlayerProjectileContact(DreamPlayer* p, int tID)
{
	return getPlayerProjectileTimeSinceContact(p, tID);
}

int getPlayerProjectileGuarded(DreamPlayer* p, int tID)
{
	return getPlayerProjectileTimeSinceGuarded(p, tID);
}

void setPlayerHasOwnPalette(DreamPlayer* p, int tHasOwnPalette)
{
	p->mHasOwnPalette = tHasOwnPalette;
}

typedef struct {
	int mDuration;
	Vector3D mAddition;
	Vector3D mMultiplier;
	Vector3D mSineAmplitude;
	int mSinePeriod;
	int mInvertAll;
	float mColorFactor;
	int mIgnoreOwnPal;
} PlayerPaletteEffectCaller;

static void setPlayerSubPlayerPaletteEffectCB(void* tCaller, void* tData) {
	PlayerPaletteEffectCaller* caller = (PlayerPaletteEffectCaller*)tCaller;
	DreamPlayer* p = (DreamPlayer*)tData;
	// A helper destroyed this frame is still in the list (until the players
	// are updated), its animation gone.
	if (p->mIsDestroyed) return;
	if (!caller->mIgnoreOwnPal && p->mHasOwnPalette) return;
	setPlayerPaletteEffect(p, caller->mDuration, caller->mAddition, caller->mMultiplier, caller->mSineAmplitude, caller->mSinePeriod, caller->mInvertAll, caller->mColorFactor, caller->mIgnoreOwnPal);
}

void setPlayerPaletteEffect(DreamPlayer* p, int tDuration, const Vector3D& tAddition, const Vector3D& tMultiplier, const Vector3D& tSineAmplitude, int tSinePeriod, int tInvertAll, float tColorFactor, int tIgnoreOwnPal)
{
	setMugenAnimationPaletteEffectForDuration(p->mAnimationElement, tDuration, tAddition, tMultiplier, tSineAmplitude, tSinePeriod, tInvertAll, tColorFactor);
	setPlayerExplodPaletteEffects(p, tDuration, tAddition, tMultiplier, tSineAmplitude, tSinePeriod, tInvertAll, tColorFactor, tIgnoreOwnPal);

	PlayerPaletteEffectCaller caller;
	caller.mDuration = tDuration;
	caller.mAddition = tAddition;
	caller.mMultiplier = tMultiplier;
	caller.mSineAmplitude = tSineAmplitude;
	caller.mSinePeriod = tSinePeriod;
	caller.mInvertAll = tInvertAll;
	caller.mColorFactor = tColorFactor;
	caller.mIgnoreOwnPal = tIgnoreOwnPal;
	list_map(&p->mHelpers, setPlayerSubPlayerPaletteEffectCB, &caller);
	int_map_map(&p->mProjectiles, setPlayerSubPlayerPaletteEffectCB, &caller);
}

void remapPlayerPalette(DreamPlayer* p, const Vector2DI& tSource, const Vector2DI& tDestination)
{
	remapMugenSpriteFilePalette(getPlayerSprites(p), tSource, tDestination, p->mRootID);
}

int getPlayerTimeLeftInHitPause(DreamPlayer* p)
{
	if (!p->mIsHitPaused) return 0;

	return p->mHitPauseDuration - p->mHitPauseNow;
}

void setPlayerSuperMoveTime(DreamPlayer* p, int tSuperMoveTime)
{
	p->mSuperMoveTime = tSuperMoveTime;
}

void setPlayerPauseMoveTime(DreamPlayer* p, int tPauseMoveTime)
{
	p->mPauseMoveTime = tPauseMoveTime;
}

// The edges as far as a player goes: the screen's sides less the stage's
// screenleft and screenright (MUGEN 1.1 and Ikemen measure from there:
// walked back to the side, BackEdgeDist 0).
static float getPlayerBoundEdgeDistanceInward(DreamPlayer* p, int tIsRightSide, int tCoordinateP) {
	return float(tIsRightSide ? getDreamStageRightEdgeMinimumPlayerDistance(tCoordinateP) : getDreamStageLeftEdgeMinimumPlayerDistance(tCoordinateP));
}

float getPlayerFrontAxisDistanceToScreen(DreamPlayer* p, int tCoordinateP)
{
	float x = getPlayerPositionX(p, tCoordinateP);
	float screenX = getPlayerScreenEdgeInFrontX(p, tCoordinateP);
	const float inward = getPlayerBoundEdgeDistanceInward(p, getPlayerIsFacingRight(p), tCoordinateP);
	if (getPlayerIsFacingRight(p)) return screenX - inward - x;
	else return x - (screenX + inward);
}

float getPlayerBackAxisDistanceToScreen(DreamPlayer* p, int tCoordinateP)
{
	float x = getPlayerPositionX(p, tCoordinateP);
	float screenX = getPlayerScreenEdgeInBackX(p, tCoordinateP);
	const float inward = getPlayerBoundEdgeDistanceInward(p, !getPlayerIsFacingRight(p), tCoordinateP);

	if (getPlayerIsFacingRight(p)) return x - (screenX + inward);
	else return screenX - inward - x;
}

// MUGEN takes half a pixel more off in the air and one lying down (in 320
// wide coordinates; Ikemen does it for MUGEN characters).
static float getPlayerEdgeBodyDistanceStateOffset(DreamPlayer* p, int tCoordinateP) {
	const auto stateType = getPlayerStateType(p);
	if (stateType == MUGEN_STATE_TYPE_AIR) return transformDreamCoordinates(0.5, 320, tCoordinateP);
	if (stateType == MUGEN_STATE_TYPE_LYING) return transformDreamCoordinates(1.0, 320, tCoordinateP);
	return 0;
}

// Negative once past the edge, as in MUGEN: Abyss's beams, helpers that
// destroy themselves at frontedgebodydist <= -15, were never destroyed
// (never below 0 here), piling up until the heap ran out.
float getPlayerFrontBodyDistanceToScreen(DreamPlayer* p, int tCoordinateP)
{
	return getPlayerFrontAxisDistanceToScreen(p, tCoordinateP) - getPlayerFrontWidthStage(p, tCoordinateP) - getPlayerEdgeBodyDistanceStateOffset(p, tCoordinateP);
}

float getPlayerBackBodyDistanceToScreen(DreamPlayer* p, int tCoordinateP)
{
	return getPlayerBackAxisDistanceToScreen(p, tCoordinateP) - getPlayerBackWidthStage(p, tCoordinateP) - getPlayerEdgeBodyDistanceStateOffset(p, tCoordinateP);
}

// The size's ground or air width, attacking or not: MUGEN 1.1 does not use
// attack.width for it (traced: Onslaught, attack.width 4, attacking, pushes
// Kung Fu Man away by his ground.front 46; Ikemen does not use it either).
float getPlayerFrontWidth(DreamPlayer* p, int tCoordinateP) {
	if (getPlayerStateType(p) == MUGEN_STATE_TYPE_AIR) {
		return float(transformDreamCoordinatesI(p->mCustomSizeData.mAirFrontWidth, getPlayerCoordinateP(p), tCoordinateP));
	}
	else {
		return float(transformDreamCoordinatesI(p->mCustomSizeData.mGroundFrontWidth, getPlayerCoordinateP(p), tCoordinateP));
	}
}

// As in MUGEN 1.1 (and Ikemen): a Width's player values are added to the
// size's for the tick, and its edge values are all there is between the
// player and the screen's side (past screenleft and screenright), the
// size not counting there. Measured in MUGEN: Kung Fu Man's 210 (Width
// 15,0) pushes one behind him 15 more; walked back he stops at screenleft
// (15) from the screen's side, BackEdgeDist and BackEdgeBodyDist 0. Here
// Width replaced the size (Chun Li xi's guard, only edge = given: no width
// at all to push with) and the size kept players 15 further from the side,
// BackEdgeDist 30.
float getPlayerFrontWidthPlayer(DreamPlayer* p, int tCoordinateP)
{
	const float width = getPlayerFrontWidth(p, tCoordinateP);
	if (!p->mWidthFlag) return width;
	return width + transformDreamCoordinates(p->mOneTickPlayerWidth.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerFrontWidthStage(DreamPlayer* p, int tCoordinateP)
{
	if (!p->mWidthFlag) return 0;
	return transformDreamCoordinates(p->mOneTickStageWidth.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerBackWidth(DreamPlayer* p, int tCoordinateP) {
	if (getPlayerStateType(p) == MUGEN_STATE_TYPE_AIR) {
		return float(transformDreamCoordinatesI(p->mCustomSizeData.mAirBackWidth, getPlayerCoordinateP(p), tCoordinateP));
	}
	else {
		return float(transformDreamCoordinatesI(p->mCustomSizeData.mGroundBackWidth, getPlayerCoordinateP(p), tCoordinateP));
	}
}

float getPlayerBackWidthPlayer(DreamPlayer* p, int tCoordinateP)
{
	const float width = getPlayerBackWidth(p, tCoordinateP);
	if (!p->mWidthFlag) return width;
	return width + transformDreamCoordinates(p->mOneTickPlayerWidth.y, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerBackWidthStage(DreamPlayer* p, int tCoordinateP)
{
	if (!p->mWidthFlag) return 0;
	return transformDreamCoordinates(p->mOneTickStageWidth.y, getPlayerCoordinateP(p), tCoordinateP);
}


static float getPlayerFrontXGeneral(DreamPlayer* p, int tCoordinateP, float(*tWidthFunction)(DreamPlayer*, int))
{
	float x = getPlayerPositionX(p, tCoordinateP);
	if (p->mFaceDirection == FACE_DIRECTION_RIGHT) return x + tWidthFunction(p, tCoordinateP);
	else return x - tWidthFunction(p, tCoordinateP);
}

float getPlayerFrontX(DreamPlayer* p, int tCoordinateP)
{
	return getPlayerFrontXGeneral(p, tCoordinateP, getPlayerFrontWidth);
}

float getPlayerFrontXPlayer(DreamPlayer* p, int tCoordinateP)
{
	return getPlayerFrontXGeneral(p, tCoordinateP, getPlayerFrontWidthPlayer);
}

float getPlayerFrontXStage(DreamPlayer* p, int tCoordinateP)
{
	return getPlayerFrontXGeneral(p, tCoordinateP, getPlayerFrontWidthStage);
}

static float getPlayerBackXGeneral(DreamPlayer* p, int tCoordinateP, float(*tWidthFunction)(DreamPlayer*, int)) {
	float x = getPlayerPositionX(p, tCoordinateP);
	if (p->mFaceDirection == FACE_DIRECTION_RIGHT) return x - tWidthFunction(p, tCoordinateP);
	else return x + tWidthFunction(p, tCoordinateP);
}

float getPlayerBackX(DreamPlayer* p, int tCoordinateP)
{
	return getPlayerBackXGeneral(p, tCoordinateP, getPlayerBackWidth);
}

float getPlayerBackXPlayer(DreamPlayer* p, int tCoordinateP)
{
	return getPlayerBackXGeneral(p, tCoordinateP, getPlayerBackWidthPlayer);
}

float getPlayerBackXStage(DreamPlayer* p, int tCoordinateP)
{
	return getPlayerBackXGeneral(p, tCoordinateP, getPlayerBackWidthStage);
}

int isPlayerInCorner(DreamPlayer* p)
{
	return isPlayerInCorner(p, !getPlayerIsFacingRight(p));
}

float getPlayerScreenEdgeInFrontX(DreamPlayer* p, int tCoordinateP)
{
	const auto x = getDreamCameraPositionX(getPlayerCoordinateP(p));

	// MUGEN's screen's sides: past the camera where it stops (getDreamPlayfieldSideMargin).
	float ret;
	if (p->mFaceDirection == FACE_DIRECTION_RIGHT) ret = x + p->mHeader->mConstants.mLocalCoordinates.x + getDreamPlayfieldRightMargin(getPlayerCoordinateP(p));
	else ret = x - getDreamPlayfieldLeftMargin(getPlayerCoordinateP(p));

	return transformDreamCoordinates(ret, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerScreenEdgeInBackX(DreamPlayer* p, int tCoordinateP)
{
	const auto x = getDreamCameraPositionX(getPlayerCoordinateP(p));

	float ret;
	if (p->mFaceDirection == FACE_DIRECTION_RIGHT) ret = x - getDreamPlayfieldLeftMargin(getPlayerCoordinateP(p));
	else ret = x + p->mHeader->mConstants.mLocalCoordinates.x + getDreamPlayfieldRightMargin(getPlayerCoordinateP(p));

	return transformDreamCoordinates(ret, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerDistanceToFrontOfOtherPlayerX(DreamPlayer* p, int tCoordinateP)
{
	DreamPlayer* otherPlayer = getPlayerOtherPlayer(p);
	float x1 = getPlayerFrontXPlayer(p, tCoordinateP);
	float x2 = getPlayerFrontXPlayer(otherPlayer, tCoordinateP);

	return std::fabs(x2-x1);
}

static float getPlayerAxisDistanceForTwoReferencesX(DreamPlayer* p1, DreamPlayer* p2, int tCoordinateP) {

	float x1 = getPlayerPositionX(p1, tCoordinateP);
	float x2 = getPlayerPositionX(p2, tCoordinateP);

	if(getPlayerIsFacingRight(p1)) return x2 - x1;
	else return x1 - x2;
}

float getPlayerAxisDistanceForTwoReferencesY(DreamPlayer* p1, DreamPlayer* p2, int tCoordinateP)
{
	float y1 = getPlayerPositionY(p1, tCoordinateP);
	float y2 = getPlayerPositionY(p2, tCoordinateP);

	return y2 - y1;
}

float getPlayerAxisDistanceX(DreamPlayer* p, int tCoordinateP)
{
	DreamPlayer* otherPlayer = getPlayerOtherPlayer(p);
	return getPlayerAxisDistanceForTwoReferencesX(p, otherPlayer, tCoordinateP);
}

float getPlayerAxisDistanceY(DreamPlayer* p, int tCoordinateP)
{
	DreamPlayer* otherPlayer = getPlayerOtherPlayer(p);
	return getPlayerAxisDistanceForTwoReferencesY(p, otherPlayer, tCoordinateP);
}

float getPlayerDistanceToRootX(DreamPlayer* p, int tCoordinateP)
{
	DreamPlayer* otherPlayer = p->mRoot;
	return getPlayerAxisDistanceForTwoReferencesX(p, otherPlayer, tCoordinateP);
}

float getPlayerDistanceToRootY(DreamPlayer* p, int tCoordinateP)
{
	DreamPlayer* otherPlayer = p->mRoot;
	return getPlayerAxisDistanceForTwoReferencesY(p, otherPlayer, tCoordinateP);
}

float getPlayerDistanceToParentX(DreamPlayer* p, int tCoordinateP)
{
	if (!p->mParent) return 0;
	DreamPlayer* otherPlayer = p->mParent;
	return getPlayerAxisDistanceForTwoReferencesX(p, otherPlayer, tCoordinateP);
}

float getPlayerDistanceToParentY(DreamPlayer* p, int tCoordinateP)
{
	if (!p->mParent) return 0;
	DreamPlayer* otherPlayer = p->mParent;
	return getPlayerAxisDistanceForTwoReferencesY(p, otherPlayer, tCoordinateP);
}

int getPlayerGroundSizeFront(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mGroundFrontWidth, getPlayerCoordinateP(p), tCoordinateP);
}

void setPlayerGroundSizeFront(DreamPlayer* p, int tGroundSizeFront, int tCoordinateP)
{
	p->mCustomSizeData.mGroundFrontWidth = transformDreamCoordinatesI(tGroundSizeFront, tCoordinateP, getPlayerCoordinateP(p));
}

int getPlayerGroundSizeBack(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mGroundBackWidth, getPlayerCoordinateP(p), tCoordinateP);
}

void setPlayerGroundSizeBack(DreamPlayer* p, int tGroundSizeBack, int tCoordinateP)
{
	p->mCustomSizeData.mGroundBackWidth = transformDreamCoordinatesI(tGroundSizeBack, tCoordinateP, getPlayerCoordinateP(p));
}

int getPlayerAirSizeFront(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mAirFrontWidth, getPlayerCoordinateP(p), tCoordinateP);
}

void setPlayerAirSizeFront(DreamPlayer* p, int tAirSizeFront, int tCoordinateP)
{
	p->mCustomSizeData.mAirFrontWidth = transformDreamCoordinatesI(tAirSizeFront, tCoordinateP, getPlayerCoordinateP(p));
}

int getPlayerAirSizeBack(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mAirBackWidth, getPlayerCoordinateP(p), tCoordinateP);
}

void setPlayerAirSizeBack(DreamPlayer* p, int tAirSizeBack, int tCoordinateP)
{
	p->mCustomSizeData.mAirBackWidth = transformDreamCoordinatesI(tAirSizeBack, tCoordinateP, getPlayerCoordinateP(p));
}

int getPlayerHeight(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mHeight, getPlayerCoordinateP(p), tCoordinateP);
}

void setPlayerHeight(DreamPlayer* p, int tHeight, int tCoordinateP)
{
	p->mCustomSizeData.mHeight = transformDreamCoordinatesI(tHeight, tCoordinateP, getPlayerCoordinateP(p));
}

static void increaseSinglePlayerRoundsExisted(DreamPlayer* p);
static void increasePlayerRoundsExistedCB(void* tCaller, void* tData) {
	(void)tCaller;
	DreamPlayer* p = (DreamPlayer*)tData;
	increaseSinglePlayerRoundsExisted(p);
}

static void increaseSinglePlayerRoundsExisted(DreamPlayer* p)
{
	p->mRoundsExisted++;
	list_map(&p->mHelpers, increasePlayerRoundsExistedCB, NULL);
}

void increasePlayerRoundsExisted()
{
	increaseSinglePlayerRoundsExisted(&gPlayerDefinition.mPlayers[0]);
	increaseSinglePlayerRoundsExisted(&gPlayerDefinition.mPlayers[1]);
}


void increasePlayerRoundsWon(DreamPlayer* p)
{
	p->mRoundsWon++;
}

int hasPlayerWonByKO(DreamPlayer* p)
{
	return isDreamRoundKO() && (getPlayerLife(getPlayerRoot(p)) > getPlayerLife(getPlayerOtherPlayer(p))) && !isTimerFinished();
}

int hasPlayerLostByKO(DreamPlayer* p)
{
	return isDreamRoundKO() && (getPlayerLife(getPlayerRoot(p)) < getPlayerLife(getPlayerOtherPlayer(p)));
}

int hasPlayerWonPerfectly(DreamPlayer* p)
{
	return hasPlayerWon(p) && p->mLife == p->mHeader->mFiles.mConstants.mHeader.mLife;
}

int hasPlayerWonByTime(DreamPlayer* p)
{
	return isDreamRoundKO() && (getPlayerLife(getPlayerRoot(p)) > getPlayerLife(getPlayerOtherPlayer(p))) && isTimerFinished();
}

int hasPlayerWon(DreamPlayer* p)
{
	return p->mRoundsWon == getRoundsToWin(); 
}

int hasPlayerLost(DreamPlayer* p)
{
	DreamPlayer* otherPlayer = getPlayerOtherPlayer(p);
	return hasPlayerWon(otherPlayer); 
}

int hasPlayerDrawn(DreamPlayer * /*p*/)
{
	return isDreamRoundDraw();
}

int hasPlayerMoveHitOtherPlayer(DreamPlayer* p)
{
	DreamMugenStateMoveType type = getPlayerStateMoveType(p);
	int isInAttackState = type == MUGEN_STATE_MOVE_TYPE_ATTACK;
	int isOtherPlayerHit = isPlayerHit(getPlayerOtherPlayer(p));
	int wasItCurrentAttack = !isHitDataActive(p);

	return isInAttackState && isOtherPlayerHit && wasItCurrentAttack;
}

int isPlayerHit(DreamPlayer* p)
{
	DreamMugenStateMoveType moveType = getPlayerStateMoveType(p);
	return moveType == MUGEN_STATE_MOVE_TYPE_BEING_HIT;
}

int getPlayerMoveReversed(DreamPlayer* p)
{
	return p->mMoveReversed;
}

int getPlayerMoveHit(DreamPlayer* p)
{
	return p->mMoveHit;
}

void setPlayerMoveHit(DreamPlayer* p)
{
	p->mMoveHit = 1;
	p->mWereMoveCountersJustSet = 1;
}

void setPlayerMoveHitReset(DreamPlayer* p)
{
	p->mMoveContactCounter = 0;
	p->mMoveHit = 0;
	p->mMoveGuarded = 0;
	p->mMoveReversed = 0;
}

int getPlayerMoveGuarded(DreamPlayer* p)
{
	return p->mMoveGuarded;
}

void setPlayerMoveGuarded(DreamPlayer* p)
{
	p->mMoveGuarded = 1;
	p->mWereMoveCountersJustSet = 1;
}

int getLastPlayerHitGuarded(DreamPlayer* p)
{
	return p->mLastHitGuarded;
}

int getPlayerFallAmountInCombo(DreamPlayer* p)
{
	return p->mFallAmountInCombo;
}

void increasePlayerFallAmountInCombo(DreamPlayer* p)
{
	p->mFallAmountInCombo++;
}

void resetPlayerFallAmountInCombo(DreamPlayer* p)
{
	p->mFallAmountInCombo = 0;
}

int getPlayerHitCount(DreamPlayer* p)
{
	return p->mHitCount;
}

int getPlayerUniqueHitCount(DreamPlayer* p)
{
	return getPlayerHitCount(p);
}

void increasePlayerHitCount(DreamPlayer* p, int tAmount)
{
	p->mHitCount += tAmount;
}

int getPlayerGetHitVarHitCount(DreamPlayer* p)
{
	return p->mGetHitVarHitCount;
}

void resetPlayerHitCount(DreamPlayer* p)
{
	p->mHitCount = 0;
	resetPlayerFallAmountInCombo(p);
}

void increasePlayerComboCounter(DreamPlayer* p, int tValue)
{
	increaseComboCounter(p, tValue);
	increaseDisplayedComboCounter(p, tValue);
}

float getPlayerAttackMultiplier(DreamPlayer* p)
{
	return p->mAttackMultiplier * getPlayerDataAttackFactor(p);
}

void setPlayerAttackMultiplier(DreamPlayer* p, float tValue)
{
	p->mAttackMultiplier = tValue;
}

float getPlayerFallDefenseMultiplier(DreamPlayer* p)
{
	int f = p->mHeader->mFiles.mConstants.mHeader.mFallDefenseUp;
	return 100.0f / (f+100);
}

void setPlayerHuman(int i, int tCustomControllerUsed)
{
	DreamPlayer* p = getRootPlayer(i);
	p->mAILevel = 0;
	setDreamCommandInputControllerUsed(i, ((tCustomControllerUsed == -1) ? i : tCustomControllerUsed));
}

void setPlayerArtificial(int i, int tValue)
{
	DreamPlayer* p = getRootPlayer(i);
	p->mAILevel = gPlayerDefinition.mSelectedAILevel[i] ? gPlayerDefinition.mSelectedAILevel[i] : tValue;
	setDreamCommandInputControllerUsed(i, -1);   // no controller: the computer's commands only
}

int isPlayerHuman(DreamPlayer* p) {
	return !getPlayerAILevel(p);
}

int getPlayerAILevel(DreamPlayer* p)
{
	return p->mAILevel;
}

void setPlayerStartLifePercentage(int tIndex, float tPercentage) {
	gPlayerDefinition.mPlayers[tIndex].mStartLifePercentage = tPercentage;
}

float getPlayerLifePercentage(DreamPlayer* p) {
	return p->mLife / (float)p->mHeader->mFiles.mConstants.mHeader.mLife;
}

void setPlayerLife(DreamPlayer* p, DreamPlayer* tLifeGivingPlayer, int tLife)
{
	int delta = tLife - p->mLife;
	addPlayerDamage(p, tLifeGivingPlayer, -delta);
}

void addPlayerLife(DreamPlayer* p, DreamPlayer* tLifeGivingPlayer, int tLife)
{
	addPlayerDamage(p, tLifeGivingPlayer, -clampLifeChange(tLife));
}

int getPlayerLife(DreamPlayer* p)
{
	return p->mLife;
}

int getPlayerLifeMax(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mLife;
}

// The power is the root's, as in MUGEN (Ikemen's powerOwner): a helper's
// Power, PowerAdd, PowerSet and the power its hits give and take are its
// player's. Each helper had its own, written to its player's bar: the
// level went down and up again at each hit, the level sound with it.
int getPlayerPower(DreamPlayer* p)
{
	return getPlayerRoot(p)->mPower;
}

int getPlayerPowerMax(DreamPlayer* p)
{
	return getPlayerRoot(p)->mHeader->mFiles.mConstants.mHeader.mPower;
}

void setPlayerPower(DreamPlayer* p, int tPower)
{
	p = getPlayerRoot(p);
	// Once the round is over it stays as it is, as in MUGEN (see Ikemen's
	// setPower).
	if (getDreamRoundStateNumber() >= 3) return;
	p->mPower = max(0, min(getPlayerPowerMax(p), tPower));

	float perc = p->mPower / (float)p->mHeader->mFiles.mConstants.mHeader.mPower;
	setDreamPowerBarPercentage(p, perc, p->mPower);
}

void addPlayerPower(DreamPlayer* p, int tPower)
{
	setPlayerPower(p, getPlayerPower(p) + tPower);
}

typedef struct {
	int mIsAttacking;

	int mIsInDistance;
	DreamPlayer* p;
} PlayerBeingAttackedSearchCaller;

// As MUGEN 1.1 and IKEMEN GO (char.go, hitDetectionPlayer): a player or
// helper is an attack to guard from all through a state of movetype A, from
// its start, not only with its HitDef active; the distance its last HitDef's
// guard.dist (kept through the state), else its attack.dist. Only from the
// HitDef, Kung Fu Man against Kung Fu Man at level 4 had half of MUGEN's
// time near an attack to guard (3% of the frames against 7-8%).
static int isPlayerAnAttackToGuard(DreamPlayer* p) {
	if (isHitDataActive(p)) return 1;
	if (!isGeneralPlayer(p) || p->mIsDestroyed || isPlayerProjectile(p)) return 0;
	return getPlayerStateMoveType(p) == MUGEN_STATE_MOVE_TYPE_ATTACK;
}

static int getPlayerAttackGuardDistance(DreamPlayer* p) {
	if (isHitDataActive(p)) return getHitDataGuardDistance(p);
	return getDefaultPlayerAttackDistance(p, getPlayerCoordinateP(p));
}

static void searchPlayerBeingAttackedRecursive(void* tCaller, void* tData) {
	PlayerBeingAttackedSearchCaller* caller = (PlayerBeingAttackedSearchCaller*)tCaller;
	DreamPlayer* p = (DreamPlayer*)tData;
	caller->mIsAttacking |= isPlayerAnAttackToGuard(p);

	list_map(&p->mHelpers, searchPlayerBeingAttackedRecursive, caller);
	int_map_map(&p->mProjectiles, searchPlayerBeingAttackedRecursive, caller);
}

int isPlayerBeingAttacked(DreamPlayer* p) {
	DreamPlayer* otherPlayer = getPlayerOtherPlayer(p);
	PlayerBeingAttackedSearchCaller caller;
	caller.mIsAttacking = 0;
	searchPlayerBeingAttackedRecursive(&caller, otherPlayer);
	return caller.mIsAttacking;
}

static void searchPlayerInGuardDistanceRecursive(void* tCaller, void* tData) {
	PlayerBeingAttackedSearchCaller* caller = (PlayerBeingAttackedSearchCaller*)tCaller;
	DreamPlayer* otherPlayer = (DreamPlayer*)tData;

	int isAttacking = isPlayerAnAttackToGuard(otherPlayer);
	if (isAttacking) {
		caller->mIsAttacking = 1;
		float dist = std::fabs(getPlayerAxisDistanceForTwoReferencesX(otherPlayer, caller->p, getPlayerCoordinateP(otherPlayer)));
		caller->mIsInDistance |= dist < getPlayerAttackGuardDistance(otherPlayer);
	}

	list_map(&otherPlayer->mHelpers, searchPlayerInGuardDistanceRecursive, caller);
	int_map_map(&otherPlayer->mProjectiles, searchPlayerInGuardDistanceRecursive, caller);
}

int isPlayerInGuardDistance(DreamPlayer* p)
{
	DreamPlayer* otherPlayer = getPlayerOtherPlayer(p);

	PlayerBeingAttackedSearchCaller caller;
	caller.mIsAttacking = 0;
	caller.mIsInDistance = 0;
	caller.p = p;

	searchPlayerInGuardDistanceRecursive(&caller, otherPlayer);

	return caller.mIsAttacking && caller.mIsInDistance;
}

int getDefaultPlayerAttackDistance(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mAttackDistance, getPlayerCoordinateP(p), tCoordinateP);
}

Position2D getPlayerHeadPosition(DreamPlayer* p, int tCoordinateP)
{
	return Vector2D(getPlayerHeadPositionX(p, tCoordinateP), getPlayerHeadPositionY(p, tCoordinateP));
}

float getPlayerHeadPositionX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mCustomSizeData.mHeadPosition.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerHeadPositionY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mCustomSizeData.mHeadPosition.y, getPlayerCoordinateP(p), tCoordinateP);
}

void setPlayerHeadPosition(DreamPlayer* p, float tX, float tY, int tCoordinateP)
{
	p->mCustomSizeData.mHeadPosition = transformDreamCoordinatesVector2D(Vector2D(tX, tY), tCoordinateP, getPlayerCoordinateP(p));
}

Position2D getPlayerMiddlePosition(DreamPlayer* p, int tCoordinateP)
{
	return Vector2D(getPlayerMiddlePositionX(p, tCoordinateP), getPlayerMiddlePositionY(p, tCoordinateP));
}

float getPlayerMiddlePositionX(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mCustomSizeData.mMidPosition.x, getPlayerCoordinateP(p), tCoordinateP);
}

float getPlayerMiddlePositionY(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinates(p->mCustomSizeData.mMidPosition.y, getPlayerCoordinateP(p), tCoordinateP);
}

void setPlayerMiddlePosition(DreamPlayer* p, float tX, float tY, int tCoordinateP)
{
	p->mCustomSizeData.mMidPosition = transformDreamCoordinatesVector2D(Vector2D(tX, tY), tCoordinateP, getPlayerCoordinateP(p));
}

int getPlayerShadowOffset(DreamPlayer* p, int tCoordinateP)
{
	return transformDreamCoordinatesI(p->mCustomSizeData.mShadowOffset, getPlayerCoordinateP(p), tCoordinateP);
}

void setPlayerShadowOffset(DreamPlayer* p, int tOffset, int tCoordinateP)
{
	p->mCustomSizeData.mShadowOffset = transformDreamCoordinatesI(tOffset, tCoordinateP, getPlayerCoordinateP(p));
}

int isPlayerHelper(DreamPlayer* p)
{
	return p->mIsHelper;
}

void setPlayerIsFacingRight(DreamPlayer* p, int tIsFacingRight)
{
	setPlayerFaceDirection(p, tIsFacingRight ? FACE_DIRECTION_RIGHT : FACE_DIRECTION_LEFT);
}

int getPlayerIsFacingRight(DreamPlayer* p)
{
	return p->mFaceDirection == FACE_DIRECTION_RIGHT;
}

void turnPlayerAround(DreamPlayer* p)
{
	setPlayerIsFacingRight(p, !getPlayerIsFacingRight(p));
}

DreamPlayer* getPlayerOtherPlayer(DreamPlayer* p) {
	return p->mOtherPlayer;
}

float getPlayerScaleX(DreamPlayer* p)
{
	return p->mCustomSizeData.mScale.x;
}

void setPlayerScaleX(DreamPlayer* p, float tScaleX)
{
	p->mCustomSizeData.mScale.x = tScaleX;
}

float getPlayerScaleY(DreamPlayer* p)
{
	return p->mCustomSizeData.mScale.y;
}

void setPlayerScaleY(DreamPlayer* p, float tScaleY)
{
	p->mCustomSizeData.mScale.y = tScaleY;
}

float getPlayerToCameraScale(DreamPlayer* p) {
	return getDreamMugenStageHandlerCameraCoordinateP() / float(getPlayerCoordinateP(p));
}

int getPlayerDoesScaleProjectiles(DreamPlayer* p)
{
	return p->mCustomSizeData.mDoesScaleProjectiles;
}

void setPlayerDoesScaleProjectiles(DreamPlayer* p, int tDoesScaleProjectiles)
{
	p->mCustomSizeData.mDoesScaleProjectiles = tDoesScaleProjectiles;
}

int getDreamHelperAmount()
{
	// Every player in the list but the two roots (projectiles are not in it).
	return list_size(&gPlayerDefinition.mAllPlayers) - 2;
}

int getPlayerRootProjectileAmount(DreamPlayer* p)
{
	return int_map_size(&p->mRoot->mProjectiles);
}

DreamPlayer * clonePlayerAsHelper(DreamPlayer* p)
{
	int helperIDInStore = stl_int_map_get_id();
	DreamPlayer* helper = &gPlayerDefinition.mHelperStore[helperIDInStore];
	*helper = *p;
	helper->mHelperIDInStore = helperIDInStore;

	resetHelperState(helper);
	setPlayerExternalDependencies(helper);
	setHandledPhysicsUpdatedByOwner(helper->mPhysicsElement, 1);
	// Its full-screen images (a super's background drawn by a helper) also
	// over the 3DS's wider sides; the characters themselves never.
	setMugenAnimationStretchedToScreenWidth(helper->mAnimationElement, 1);
	// A new helper has no animation (nothing drawn, no boxes) until its
	// state gives it one, as in MUGEN and Ikemen: Cammy's helper in a state
	// she lacks (90900) was a second Cammy standing there.
	if (hasMugenAnimation(&helper->mHeader->mFiles.mAnimations, -1)) {
		changeMugenAnimation(helper->mAnimationElement, getMugenAnimation(&helper->mHeader->mFiles.mAnimations, -1));
	}
	loadPlayerShadow(helper);
	loadPlayerReflection(helper);
	loadPlayerDebug(helper);
	setDreamRegisteredStateToHelperMode(helper->mRegisteredStateMachine);

	helper->mParent = p;
	helper->mIsHelper = 1;
	helper->mIsPlayerTypeHelper = 0;
	helper->mIsCameraFollowing.x = helper->mIsCameraFollowing.y = 0;
	helper->mUniqueID = ++gPlayerDefinition.mUniqueIDCounter;
	helper->mHelperIDInParent = list_push_back(&p->mHelpers, helper);
	helper->mHelperIDInRoot = list_push_back(&gPlayerDefinition.mAllPlayers, helper);

	return helper;
}

typedef struct {
	DreamPlayer* mParent;

} MovePlayerHelperCaller;

static int moveSinglePlayerHelper(void* tCaller, void* tData) {
	MovePlayerHelperCaller* caller = (MovePlayerHelperCaller*)tCaller;
	DreamPlayer* helper = (DreamPlayer*)tData;
	DreamPlayer* parent = caller->mParent;
	DreamPlayer* parentParent = parent->mParent;
	
	helper->mParent = parentParent;
	helper->mHelperIDInParent = list_push_back(&parentParent->mHelpers, helper);

	return 1;
}

static void movePlayerHelpersToParent(DreamPlayer* p) {
	MovePlayerHelperCaller caller;
	caller.mParent = p;
	list_remove_predicate(&p->mHelpers, moveSinglePlayerHelper, &caller);
	delete_list(&p->mHelpers);
}

static void removePlayerBindingCB(void* tCaller, void* tData) {
	(void)tCaller;
	DreamPlayer* p = (DreamPlayer*)tData;
	removePlayerBindingInternal(p);
}

static void removePlayerBoundHelpers(DreamPlayer* p) {
	list_map(&p->mBoundHelpers, removePlayerBindingCB, NULL);
	delete_list(&p->mBoundHelpers);
}

static void destroyGeneralPlayer(DreamPlayer* p) {
	removeAllExplodsForPlayer(p);
	removePlayerAfterImage(p);
	removeMugenAnimation(p->mAnimationElement);
	removeMugenAnimation(p->mShadow.mAnimationElement);
	removeMugenAnimation(p->mReflection.mAnimationElement);
	removeMugenText(p->mDebug.mCollisionTextID);
	removeFromPhysicsHandler(p->mPhysicsElement);
	p->mIsDestroyed = 1;
}

int destroyPlayer(DreamPlayer* p)
{
	// DestroySelf on a character itself does nothing, as in MUGEN, without
	// a word: New Kyouki's states ask for it thousands of times a fight.
	if (!p->mIsHelper) return 0;
	if (p->mIsDestroyed) {
		logWarningFormat("Warning: trying to destroy destroyed player %d %d. Ignoring.\n", p->mRootID, p->mID);
		return 0;
	}

	assert(p->mIsHelper);
	assert(p->mParent);
	assert(p->mHelperIDInParent != -1);

	logFormat("destroy %d %d\n", p->mRootID, p->mID);

	list_remove(&gPlayerDefinition.mAllPlayers, p->mHelperIDInRoot);
	removePlayerBoundHelpers(p);
	removePlayerBindingInternal(p);
	movePlayerHelpersToParent(p);
	destroyGeneralPlayer(p);
	return 1;
}

int getPlayerID(DreamPlayer* p)
{
	return p->mID;
}

void setPlayerID(DreamPlayer* p, int tID)
{
	logFormat("%d add helper %d\n", p->mRootID, tID);
	p->mID = tID;
}

void setPlayerHelperControl(DreamPlayer* p, int tCanControl)
{
	if (!tCanControl) {
		setDreamRegisteredStateDisableCommandState(p->mRegisteredStateMachine);
	}
}

static void addProjectileToRoot(DreamPlayer* tPlayer, DreamPlayer* tProjectile) {
	DreamPlayer* root = tPlayer->mRoot;
	tProjectile->mProjectileID = int_map_push_back(&root->mProjectiles, tProjectile);
}

DreamPlayer * createNewProjectileFromPlayer(DreamPlayer* p)
{
	int helperIDInStore = stl_int_map_get_id();
	DreamPlayer* helper = &gPlayerDefinition.mHelperStore[helperIDInStore];
	*helper = *p;
	helper->mHelperIDInStore = helperIDInStore;

	resetHelperState(helper);
	// Its damage is scaled by its creator's AttackMulSet as it was when it
	// was fired, as in MUGEN (and Ikemen): Onslaught's Shockwave helpers set
	// it to his damage dampener just before firing theirs.
	helper->mAttackMultiplier = p->mAttackMultiplier;
	setPlayerExternalDependencies(helper);
	// Its full-screen images (a super's background drawn by a helper) also
	// over the 3DS's wider sides; the characters themselves never.
	setMugenAnimationStretchedToScreenWidth(helper->mAnimationElement, 1);
	loadPlayerShadow(helper);
	loadPlayerReflection(helper);
	loadPlayerDebug(helper);
	disableDreamRegisteredStateMachine(helper->mRegisteredStateMachine);
	addProjectileToRoot(p, helper);
	addAdditionalProjectileData(helper);
	setPlayerPhysics(helper, MUGEN_STATE_PHYSICS_NONE);
	setPlayerIsFacingRight(helper, getPlayerIsFacingRight(p));
	helper->mParent = p;
	helper->mIsProjectile = 1;
	assert(!stl_set_contains(gPlayerDefinition.mAllProjectiles, helper));
	gPlayerDefinition.mAllProjectiles.insert(helper);

	return helper;
}

static void removeProjectileFromPlayer(DreamPlayer* p) {
	DreamPlayer* root = getPlayerRoot(p);
	int_map_remove(&root->mProjectiles, p->mProjectileID);
}

void removeProjectile(DreamPlayer* p) {
	assert(p->mIsProjectile);
	assert(p->mProjectileID != -1);
	const auto eraseAmount = gPlayerDefinition.mAllProjectiles.erase(p);
	(void)eraseAmount;
	assert(eraseAmount);
	removeAdditionalProjectileData(p);
	removeProjectileFromPlayer(p);
	unloadHelperStateWithoutFreeingOwnedHelpersAndProjectile(p);
	destroyGeneralPlayer(p);
	updatePlayerDestruction(p);
}

// gethitvar(ctrltime): guard.ctrltime or airguard.ctrltime guarded, the
// hit's own hit time otherwise, as in MUGEN (it was the guard's for hits).
int getPlayerControlTime(DreamPlayer* p)
{
	return p->mGetHitVarCtrlTime;
}

int getPlayerGetHitVarAnimType(DreamPlayer* p)
{
	return p->mGetHitVarAnimType;
}

int getPlayerRecoverTime(DreamPlayer* p)
{
	if (!p->mIsLyingDown) return 0;
	return p->mHeader->mFiles.mConstants.mHeader.mLiedownTime - p->mLyingDownTime;
}

void setPlayerTempScaleActive(DreamPlayer* p, const Vector2D& tScale)
{
	p->mTempScale = tScale;
}

void setPlayerDrawAngleActive(DreamPlayer* p)
{
	p->mIsAngleActive = 1;
}

void addPlayerDrawAngle(DreamPlayer* p, float tAngle)
{
	p->mAngle += tAngle;
}

void multiplyPlayerDrawAngle(DreamPlayer* p, float tFactor)
{
	p->mAngle *= tFactor;
}

void setPlayerDrawAngleValue(DreamPlayer* p, float tAngle)
{
	p->mAngle = tAngle;
}

static int isHelperBoundToPlayer(DreamPlayer* tHelper, DreamPlayer* tTestBind) {
	if (!tHelper->mIsBound) return 0;
	return tHelper->mBoundTarget == tTestBind;
}

static void bindHelperToPlayer(DreamPlayer* tHelper, DreamPlayer* tBind, int tTime, int tFacing, const Vector2D& tOffsetCameraSpace, DreamPlayerBindPositionType tType) {
	removePlayerBindingInternal(tHelper);
	tHelper->mIsBound = 1;
	tHelper->mIsBoundByTargetBind = 0;
	tHelper->mBoundNow = 0;
	tHelper->mBoundDuration = tTime;
	tHelper->mBoundFaceSet = tFacing;
	tHelper->mBoundOffsetCameraSpace = tOffsetCameraSpace;
	tHelper->mBoundPositionType = tType;
	tHelper->mBoundTarget = tBind;

	if (isHelperBoundToPlayer(tBind, tHelper)) {
		removePlayerBindingInternal(tBind);
	}

	updateBindingPosition(tHelper);

	tHelper->mBoundID = list_push_back(&tBind->mBoundHelpers, tHelper);
}

void bindPlayerToRoot(DreamPlayer* p, int tTime, int tFacing, const Vector2D& tOffset, int tCoordinateP)
{
	bindHelperToPlayer(p, p->mRoot, tTime, tFacing, transformDreamCoordinatesVector2D(tOffset, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP()), PLAYER_BIND_POSITION_TYPE_AXIS);
}

void bindPlayerToParent(DreamPlayer* p, int tTime, int tFacing, const Vector2D& tOffset, int tCoordinateP)
{
	bindHelperToPlayer(p, p->mParent, tTime, tFacing, transformDreamCoordinatesVector2D(tOffset, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP()), PLAYER_BIND_POSITION_TYPE_AXIS);
}

typedef struct {
	DreamPlayer* mBindRoot;
	int mID;
	Position mOffset;
	int mTime;
	DreamPlayerBindPositionType mBindPositionType; 
} BindPlayerTargetsCaller;

void bindPlayerToTarget(DreamPlayer* p, int tTime, const Vector2D& tOffset, DreamPlayerBindPositionType tBindPositionType, int tID, int tCoordinateP)
{
	const auto offsetCameraSpace = transformDreamCoordinatesVector2D(tOffset, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());
	for (const auto& targetPair : p->mActiveTargets) {
		if (!isPlayer(targetPair.second)) continue;
		if (tID == -1 || tID == targetPair.first) {
			bindHelperToPlayer(p, targetPair.second, tTime + 1, 0, offsetCameraSpace, tBindPositionType);
		}
	}
}

int isPlayerBound(DreamPlayer* p)
{
	return p->mIsBound;
}

void bindPlayerTargetToPlayer(DreamPlayer* p, int tTime, const Vector2D& tOffset, int tID, int tCoordinateP)
{
	const auto offsetCameraSpace = transformDreamCoordinatesVector2D(tOffset, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());
	for (const auto& targetPair : p->mActiveTargets) {
		if (!isPlayer(targetPair.second)) continue;
		if (tID == -1 || tID == targetPair.first) {
			bindHelperToPlayer(targetPair.second, p, tTime + 1, 0, offsetCameraSpace, PLAYER_BIND_POSITION_TYPE_AXIS);
			targetPair.second->mIsBoundByTargetBind = 1;
		}
	}
}

static void performOnPlayerTargetsWithID(DreamPlayer* p, int tID, const std::function<void(DreamPlayer*)>& tFunc)
{
	for (const auto& targetPair : p->mActiveTargets) {
		if (!isPlayer(targetPair.second)) continue;
		if (tID == -1 || tID == targetPair.first) {
			tFunc(targetPair.second);
		}
	}
}

void addPlayerTargetLife(DreamPlayer* p, DreamPlayer* tLifeGivingPlayer, int tID, int tLife, int tCanKill, int tIsAbsolute)
{
	const std::function<void(DreamPlayer*)> func = [&tLifeGivingPlayer, &tLife, &tCanKill, &tIsAbsolute](DreamPlayer* tPlayer){
		// Scaled by the target's defense only: TargetLifeAdd ignores the
		// attacker's AttackMulSet, as in MUGEN (and Ikemen). Onslaught's orbs
		// (11200) end with 62 damage, not 62 times his damage dampener.
		if (!tIsAbsolute) {
			const auto defenseMultiplier = getInvertedPlayerDefenseMultiplier(tPlayer);
			if (defenseMultiplier != 1.0) tLife = scaleLifeChange(tLife, (double)defenseMultiplier);
		}
		tLife = clampLifeChange(tLife);

		int playerLife = getPlayerLife(tPlayer);
		if (!tCanKill && (long long)playerLife + tLife <= 0) {
			tLife = -(playerLife - 1);
		}

		addPlayerDamage(tPlayer, tLifeGivingPlayer, -tLife);
	};

	performOnPlayerTargetsWithID(p, tID, func);
}

void addPlayerTargetPower(DreamPlayer* p, int tID, int tPower)
{
	const std::function<void(DreamPlayer*)> func = [&tPower](DreamPlayer* tPlayer) {
		addPlayerPower(tPlayer, tPower);
	};

	performOnPlayerTargetsWithID(p, tID, func);
}

void addPlayerTargetVelocityX(DreamPlayer* p, int tID, float tValue, int tCoordinateP)
{
	const std::function<void(DreamPlayer*)> func = [&tValue, &tCoordinateP](DreamPlayer* tPlayer) {
		addPlayerVelocityX(tPlayer, tValue, tCoordinateP);
	};

	performOnPlayerTargetsWithID(p, tID, func);
}

void addPlayerTargetVelocityY(DreamPlayer* p, int tID, float tValue, int tCoordinateP)
{
	const std::function<void(DreamPlayer*)> func = [&tValue, &tCoordinateP](DreamPlayer* tPlayer) {
		addPlayerVelocityY(tPlayer, tValue, tCoordinateP);
	};

	performOnPlayerTargetsWithID(p, tID, func);
}

void setPlayerTargetVelocityX(DreamPlayer* p, int tID, float tValue, int tCoordinateP)
{
	const std::function<void(DreamPlayer*)> func = [&tValue, &tCoordinateP](DreamPlayer* tPlayer) {
		setPlayerVelocityX(tPlayer, tValue, tCoordinateP);
	};

	performOnPlayerTargetsWithID(p, tID, func);
}

void setPlayerTargetVelocityY(DreamPlayer* p, int tID, float tValue, int tCoordinateP)
{
	const std::function<void(DreamPlayer*)> func = [&tValue, &tCoordinateP](DreamPlayer* tPlayer) {
		setPlayerVelocityY(tPlayer, tValue, tCoordinateP);
	};

	performOnPlayerTargetsWithID(p, tID, func);
}

void setPlayerTargetControl(DreamPlayer* p, int tID, int tControl)
{
	const std::function<void(DreamPlayer*)> func = [&tControl](DreamPlayer* tPlayer) {
		setPlayerControl(tPlayer, tControl);
	};

	performOnPlayerTargetsWithID(p, tID, func);
}

void setPlayerTargetHitOver(DreamPlayer* p, int tID)
{
	const std::function<void(DreamPlayer*)> func = [](DreamPlayer* tPlayer) {
		if (!isPlayerHitShakeOver(tPlayer))
		{
			setPlayerHitShakeOver(tPlayer);
		}
		if (!isPlayerHitOver(tPlayer))
		{
			setPlayerHitOver(tPlayer);
		}
	};

	performOnPlayerTargetsWithID(p, tID, func);
}

void setPlayerTargetFacing(DreamPlayer* p, int tID, int tFacing)
{
	const std::function<void(DreamPlayer*)> func = [&p, &tFacing](DreamPlayer* tPlayer) {
		if (tFacing == 1) {
			setPlayerIsFacingRight(tPlayer, getPlayerIsFacingRight(p));
		}
		else {
			setPlayerIsFacingRight(tPlayer, !getPlayerIsFacingRight(p));
		}
	};

	performOnPlayerTargetsWithID(p, tID, func);
}

void changePlayerTargetState(DreamPlayer* p, int tID, int tNewState)
{
	const std::function<void(DreamPlayer*)> func = [&p, &tNewState](DreamPlayer* tPlayer) {
		// this hangs on Dreamcast if we don't init it delayed
		static int traceTargets = -1;
		if (traceTargets < 0) traceTargets = getenv("DOLMEXICA_TRACE_TARGETS") ? 1 : 0;
		if (traceTargets && (isPlayerHelper(tPlayer) || isPlayerProjectile(tPlayer))) {
			printf("TRACE targetstate->nonroot: attacker(root=%d id=%d state=%d) redirects %s(root=%d id=%d state=%d) to state %d\n",
				p->mRootID, p->mID, getPlayerState(p),
				isPlayerHelper(tPlayer) ? "helper" : "projectile",
				tPlayer->mRootID, tPlayer->mID, getPlayerState(tPlayer), tNewState);
			fflush(stdout);
		}
		changeDreamHandledStateMachineStateToOtherPlayerStateMachineWithoutInit(tPlayer->mRegisteredStateMachine, p->mRegisteredStateMachine, tNewState);
	};

	performOnPlayerTargetsWithID(p, tID, func);
}

typedef struct {
	int mSearchID;
	DreamPlayer* mPlayer;

} SearchPlayerIDCaller;

static DreamPlayer* searchSinglePlayerForID(DreamPlayer* p, int tID);

static void searchPlayerForIDCB(void* tCaller, void* tData) {
	SearchPlayerIDCaller* caller = (SearchPlayerIDCaller*)tCaller;
	DreamPlayer* p = (DreamPlayer*)tData;

	DreamPlayer* ret = searchSinglePlayerForID(p, caller->mSearchID);
	if (ret != NULL) {
		caller->mPlayer = ret;
	}
}

static DreamPlayer* searchSinglePlayerForID(DreamPlayer* p, int tID) {
	if (!p->mIsDestroyed && p->mUniqueID == tID) return p;

	SearchPlayerIDCaller caller;
	caller.mSearchID = tID;
	caller.mPlayer = NULL;
	list_map(&p->mHelpers, searchPlayerForIDCB, &caller);

	return caller.mPlayer;
}

int doesPlayerIDExist(DreamPlayer* p, int tID)
{
	return getPlayerByIDOrNullIfNonexistant(p, tID) != NULL;
}

// Any player with that ID, the other one and its helpers too, as in MUGEN.
DreamPlayer * getPlayerByIDOrNullIfNonexistant(DreamPlayer* /*p*/, int tID)
{
	for (int i = 0; i < 2; i++) {
		DreamPlayer* ret = searchSinglePlayerForID(&gPlayerDefinition.mPlayers[i], tID);
		if (ret) return ret;
	}
	return NULL;
}

int getPlayerUniqueID(DreamPlayer* p)
{
	return p->mUniqueID;
}

int getPlayerRoundsExisted(DreamPlayer* p)
{
	return p->mRoundsExisted;
}

int getPlayerPaletteNumber(DreamPlayer* p)
{
	return getPlayerRoot(p)->mPaletteNumber;
}

void setPlayerScreenBoundForTick(DreamPlayer* p, int tIsBoundToScreen, int tIsCameraFollowingX, int tIsCameraFollowingY)
{
	p->mIsBoundToScreenForTick = tIsBoundToScreen;
	p->mIsCameraFollowing.x = tIsCameraFollowingX;
	p->mIsCameraFollowing.y = tIsCameraFollowingY;
}

void setPlayerScreenBoundForever(DreamPlayer* p, int tIsBoundToScreen)
{
	p->mIsBoundToScreenForever = tIsBoundToScreen;
}

static void resetPlayerHitBySlotGeneral(DreamPlayer* p, int tSlot) {
	p->mNotHitBy[tSlot].mFlag2.clear();
	p->mNotHitBy[tSlot].mNow = 0;
	p->mNotHitBy[tSlot].mIsActive = 1;
}

void resetPlayerHitBy(DreamPlayer* p, int tSlot)
{
	resetPlayerHitBySlotGeneral(p, tSlot);
	p->mNotHitBy[tSlot].mIsHitBy = 1;
}

void resetPlayerNotHitBy(DreamPlayer* p, int tSlot)
{
	resetPlayerHitBySlotGeneral(p, tSlot);
	p->mNotHitBy[tSlot].mIsHitBy = 0;
}

void setPlayerNotHitByFlag1(DreamPlayer* p, int tSlot, const char* tFlag)
{
	p->mNotHitBy[tSlot].mFlag1 = std::string(tFlag);
	turnStringLowercase(p->mNotHitBy[tSlot].mFlag1);
}

void addPlayerNotHitByFlag2(DreamPlayer* p, int tSlot, const char* tFlag)
{
	std::string nFlag = copyOverCleanHitDefAttributeFlag(tFlag);
	turnStringLowercase(nFlag);
	// A class alone is all three of its types, as MUGEN reads it (see
	// Ikemen's attrMask): N, S, and H or A for hyper.
	if (nFlag.size() == 1 && (nFlag[0] == 'n' || nFlag[0] == 's' || nFlag[0] == 'h' || nFlag[0] == 'a')) {
		const char attackClass = nFlag[0] == 'a' ? 'h' : nFlag[0];
		for (const char attackType : { 'a', 't', 'p' }) {
			p->mNotHitBy[tSlot].mFlag2.push_back(std::string(1, attackClass) + attackType);
		}
		return;
	}
	if (nFlag.size() != 2) {
		logWarningFormat("Unable to parse nothitby flag %s. Ignoring.", tFlag);
		return;
	}

	p->mNotHitBy[tSlot].mFlag2.push_back(nFlag);
}

void setPlayerNotHitByTime(DreamPlayer* p, int tSlot, int tTime)
{
	p->mNotHitBy[tSlot].mTime = tTime;
}

int getDefaultPlayerSparkNumberIsInPlayerFile(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mIsSparkNoInPlayerFile;
}

int getDefaultPlayerSparkNumber(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mSparkNo;
}

int getDefaultPlayerGuardSparkNumberIsInPlayerFile(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mIsGuardSparkNoInPlayerFile;
}

int getDefaultPlayerGuardSparkNumber(DreamPlayer* p)
{
	return p->mHeader->mFiles.mConstants.mHeader.mGuardSparkNo;
}

int isPlayerProjectile(DreamPlayer* p)
{
	return p->mIsProjectile;
}

int isPlayerHomeTeam(DreamPlayer* p)
{
	return p->mRootID;
}

void setPlayerDrawOffsetX(DreamPlayer* p, float tValue, int tCoordinateP) {
	tValue = transformDreamCoordinates(tValue, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());
	const auto pos = getMugenAnimationPosition(p->mAnimationElement);
	const auto basePos = getDreamStageCoordinateSystemOffset(getDreamMugenStageHandlerCameraCoordinateP());
	auto newPos = basePos + transformDreamCoordinatesVector2D(Vector2D(p->mCustomSizeData.mDrawOffset.x, p->mCustomSizeData.mDrawOffset.y), getPlayerCoordinateP(p), getDreamMugenStageHandlerCameraCoordinateP());

	newPos.x += tValue;
	newPos.y = pos.y;
	p->mDrawOffset.x = tValue;

	setMugenAnimationPosition(p->mAnimationElement, newPos.xyz(pos.z));
}

void setPlayerDrawOffsetY(DreamPlayer* p, float tValue, int tCoordinateP) {
	tValue = transformDreamCoordinates(tValue, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP());
	const auto pos = getMugenAnimationPosition(p->mAnimationElement);
	const auto basePos = getDreamStageCoordinateSystemOffset(getDreamMugenStageHandlerCameraCoordinateP());
	auto newPos = basePos + transformDreamCoordinatesVector2D(Vector2D(p->mCustomSizeData.mDrawOffset.x, p->mCustomSizeData.mDrawOffset.y), getPlayerCoordinateP(p), getDreamMugenStageHandlerCameraCoordinateP());

	newPos.x = pos.x;
	newPos.y += tValue;
	p->mDrawOffset.y = tValue;

	setMugenAnimationPosition(p->mAnimationElement, newPos.xyz(pos.z));
}

void setPlayerOneFrameTransparency(DreamPlayer* p, BlendType tType, int tAlphaSource, int tAlphaDest)
{
	setMugenAnimationBlendType(p->mAnimationElement, tType);
	setMugenAnimationTransparency(p->mAnimationElement, tAlphaSource / 256.0f);
	setMugenAnimationDestinationTransparency(p->mAnimationElement, tAlphaDest / 256.0f);
	p->mTransparencyFlag = 1;
}

void setPlayerWidthOneFrame(DreamPlayer* p, const Vector2DI& tEdgeWidth, const Vector2DI& tPlayerWidth, int tCoordinateP)
{
	p->mOneTickStageWidth = transformDreamCoordinatesVector2DI(tEdgeWidth, tCoordinateP, getPlayerCoordinateP(p));
	p->mOneTickPlayerWidth = transformDreamCoordinatesVector2DI(tPlayerWidth, tCoordinateP, getPlayerCoordinateP(p));

	p->mWidthFlag = 1;
}

void addPlayerDust(DreamPlayer* p, int tDustIndex, const Position2D& tPos, int tSpacing, int tCoordinateP)
{
	int time = getDreamGameTime();
	int since = time - p->mDustClouds[tDustIndex].mLastDustTime;
	if (since < tSpacing) return;

	p->mDustClouds[tDustIndex].mLastDustTime = time;
	const auto playerPosition = getPlayerPosition(p, getDreamMugenStageHandlerCameraCoordinateP());
	const auto pos = transformDreamCoordinatesVector2D(tPos, tCoordinateP, getDreamMugenStageHandlerCameraCoordinateP()) + playerPosition;
	addDreamDustCloud(pos.xyz(DUST_Z), getPlayerIsFacingRight(p));
}

VictoryType getPlayerVictoryType(DreamPlayer* p)
{
	DreamPlayer* otherPlayer = getPlayerOtherPlayer(p);

	if (isTimerFinished()) {
		return VICTORY_TYPE_TIMEOVER;
	}
	else if (otherPlayer->mSuicideWinFlag) {
		return VICTORY_TYPE_SUICIDE;
	}
	else if (getActiveHitDataAttackType(otherPlayer) == MUGEN_ATTACK_TYPE_THROW) {
		return VICTORY_TYPE_THROW;
	}
	else if (otherPlayer->mCheeseWinFlag) {
		return VICTORY_TYPE_CHEESE;
	}
	else if (getActiveHitDataAttackClass(otherPlayer) == MUGEN_ATTACK_CLASS_HYPER) {
		return VICTORY_TYPE_HYPER;
	}
	else if (getActiveHitDataAttackClass(otherPlayer) == MUGEN_ATTACK_CLASS_SPECIAL) {
		return VICTORY_TYPE_SPECIAL;
	}
	else {
		return VICTORY_TYPE_NORMAL;
	}
}

int isPlayerAtFullLife(DreamPlayer* p)
{
	return getPlayerLife(p) == getPlayerLifeMax(p);
}

int getPlayerVictoryQuoteIndex(DreamPlayer* p) {
	return p->mHeader->mFiles.mConstants.mQuoteData.mVictoryQuoteIndex;
}

void setPlayerVictoryQuoteIndex(DreamPlayer* p, int tIndex)
{
	if(p->mIsHelper) return;
	p->mHeader->mFiles.mConstants.mQuoteData.mVictoryQuoteIndex = tIndex;
}

void setPlayersToTrainingMode()
{
	gPlayerDefinition.mIsInTrainingMode = 1;
}

void setPlayersToRealFightMode()
{
	gPlayerDefinition.mIsInTrainingMode = 0;
}

int isPlayer(DreamPlayer* p)
{
	return list_contains(&gPlayerDefinition.mAllPlayers, p);
}

int isValidPlayerOrProjectile(DreamPlayer* p)
{
	return list_contains(&gPlayerDefinition.mAllPlayers, p) || stl_set_contains(gPlayerDefinition.mAllProjectiles, p);
}

int isGeneralPlayer(DreamPlayer* p)
{
	if (!p) return 0;
	if ((isPlayerHelper(p) || isPlayerProjectile(p)) && !stl_map_contains(gPlayerDefinition.mHelperStore, p->mHelperIDInStore)) return 0;
	return !isPlayerDestroyed(p);
}

int isPlayerTargetValid(DreamPlayer* p) {
	return p && !isPlayerDestroyed(p);
}

int isPlayerCollisionDebugActive() {
	return gPlayerDefinition.mIsCollisionDebugActive;
}

static void setPlayerCollisionDebugRecursiveCB(void* tCaller, void* tData) {
	(void)tCaller;
	DreamPlayer* p = (DreamPlayer*)tData;
	setMugenAnimationCollisionDebug(p->mAnimationElement, gPlayerDefinition.mIsCollisionDebugActive);

	if (!gPlayerDefinition.mIsCollisionDebugActive) {
		char text[3];
		text[0] = '\0';
		changeMugenText(p->mDebug.mCollisionTextID, text);
	}
}

void setPlayerCollisionDebug(int tIsActive) {
	gPlayerDefinition.mIsCollisionDebugActive = tIsActive;
	list_map(&gPlayerDefinition.mAllPlayers, setPlayerCollisionDebugRecursiveCB, NULL);
}

void turnPlayerTowardsOtherPlayer(DreamPlayer* p) {
	DreamPlayer* p2 = getPlayerOtherPlayer(p);

	float x1 = getHandledPhysicsPositionReference(p->mPhysicsElement)->x;
	float x2 = getHandledPhysicsPositionReference(p2->mPhysicsElement)->x;

	if (x1 > x2) setPlayerFaceDirection(p, FACE_DIRECTION_LEFT);
	else if (x1 < x2) setPlayerFaceDirection(p, FACE_DIRECTION_RIGHT);
}

int isPlayerInputAllowed(DreamPlayer* p)
{
	return (getGameMode() != GAME_MODE_OSU) || isOsuPlayerCommandInputAllowed(p->mRootID);
}

int getPlayerTimeDilationUpdates(DreamPlayer* p)
{
	return p->mTimeDilatationUpdates;
}

float getPlayerSpeed(DreamPlayer* p)
{
	return p->mTimeDilatation;
}

typedef struct {
	float mSpeed;
} SetPlayerSpeedCaller;

static void setSinglePlayerSpeed(DreamPlayer* p, float tSpeed) {
	p->mTimeDilatation = tSpeed;
	setMugenAnimationSpeed(p->mAnimationElement, tSpeed);
	setMugenAnimationSpeed(p->mShadow.mAnimationElement, tSpeed);
	setMugenAnimationSpeed(p->mReflection.mAnimationElement, tSpeed);
	setHandledPhysicsSpeed(p->mPhysicsElement, tSpeed);
	setDreamHandledStateMachineSpeed(p->mRegisteredStateMachine, tSpeed);
}

static void setSinglePlayerSpeedCB(SetPlayerSpeedCaller* tCaller, DreamPlayer* tData) {
	setSinglePlayerSpeed(tData, tCaller->mSpeed);
}

static void setSinglePlayerSpeedCBOld(void* tCaller, void* tData) {
	SetPlayerSpeedCaller* caller = (SetPlayerSpeedCaller*)tCaller;
	DreamPlayer* player = (DreamPlayer*)tData;
	setSinglePlayerSpeedCB(caller, player);
}

void setPlayersSpeed(float tSpeed)
{
	SetPlayerSpeedCaller caller;
	caller.mSpeed = tSpeed;
	list_map(&gPlayerDefinition.mAllPlayers, setSinglePlayerSpeedCBOld, &caller);
	stl_set_map(gPlayerDefinition.mAllProjectiles, setSinglePlayerSpeedCB, &caller);
}

typedef struct {
	float mMultiplier;
} SetPlayerSuperDefenseMultiplierCaller;

static void setSinglePlayerSuperDefenseMultiplierRecursive(DreamPlayer* tPlayer, float tMultiplier);

static void setSinglePlayerSuperDefenseMultiplierRecursiveCB(void* tCaller, void* tData) {
	auto caller = (SetPlayerSuperDefenseMultiplierCaller*)tCaller;
	setSinglePlayerSuperDefenseMultiplierRecursive((DreamPlayer*)tData, caller->mMultiplier);
}

static void setSinglePlayerSuperDefenseMultiplierRecursive(DreamPlayer* tPlayer, float tMultiplier) {
	if (!isGeneralPlayer(tPlayer)) return;

	// Each SuperPause multiplies it, on whoever is being hit (MUGEN, Ikemen:
	// "stacks", the state's move type deciding); back to 1 when a hit is
	// over. New Kyouki's 4200 calls 86
	// in a row: his trapped opponent's defense soars, and the hyper's last
	// projectile (999) takes some 1 a hit, 97 in all (set, not multiplied,
	// it took all of his life).
	if (getPlayerStateMoveType(tPlayer) == MUGEN_STATE_MOVE_TYPE_BEING_HIT) {
		setPlayerSuperDefenseMultiplier(tPlayer, std::min(tPlayer->mSuperDefenseMultiplier * tMultiplier, 1e30f));
	}

	SetPlayerSuperDefenseMultiplierCaller caller;
	caller.mMultiplier = tMultiplier;
	list_map(&tPlayer->mHelpers, setSinglePlayerSuperDefenseMultiplierRecursiveCB, &caller);
}

void setPlayerTargetsSuperDefenseMultiplier(DreamPlayer* tPlayer, float tMultiplier)
{
	auto rootPlayer = getPlayerRoot(getPlayerOtherPlayer(tPlayer));
	setSinglePlayerSuperDefenseMultiplierRecursive(rootPlayer, tMultiplier);
}

Vector3DI getIsCameraFollowingPlayer(DreamPlayer* p)
{
	return p->mIsCameraFollowing;
}

int parsePlayerSoundEffectChannel(int tChannel, DreamPlayer* tPlayer) {
	if (tChannel == -1) return -1;

#ifdef __3DS__
	// [3DS] The DSP's 23 channels: a player's 0 to 7 (the others wrap) on 1
	// to 8, the other's on 9 to 16 (the PC's mapping gave 0 and 32 and up,
	// not there: voices, mostly on channel 0, were never heard).
	return 1 + tPlayer->mRootID * 8 + ((tChannel % 8) + 8) % 8;
#endif

	static const auto CHANNEL_AMOUNT = 64;
	static const auto STEREO_CHANNEL_FACTOR = 2;
	static const auto CHANNEL_AMOUNT_PER_PLAYER = (CHANNEL_AMOUNT / STEREO_CHANNEL_FACTOR) / 2;
	return (CHANNEL_AMOUNT_PER_PLAYER * tPlayer->mRootID + tChannel) * STEREO_CHANNEL_FACTOR;
}

float getPlayerVolumeModifier(DreamPlayer* tPlayer)
{
	return clamp(tPlayer->mHeader->mFiles.mConstants.mHeader.mSoundVolumeFactor, 0.0f, 1.0f);
}

float getPlayerMidiVolumeForPrism(DreamPlayer* tPlayer)
{
	return parseGameMidiVolumeToPrism(getGameMidiVolume()) * getPlayerVolumeModifier(tPlayer);
}
