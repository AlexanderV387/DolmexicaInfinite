#include "stage.h"

#include <stdio.h>
#include <sys/stat.h>
#include <assert.h>
#include <algorithm>

#include <prism/memoryhandler.h>
#include <prism/log.h>
#include <prism/system.h>
#include <prism/animation.h>
#include <prism/stagehandler.h>
#include <prism/math.h>
#include <prism/input.h>
#include <prism/mugendefreader.h>
#include <prism/mugenspritefilereader.h>
#include <prism/sound.h>
#include <prism/screeneffect.h>

#include "playerdefinition.h"
#include "mugenstagehandler.h"
#include "mugenbackgroundstatehandler.h"
#include "mugensound.h"
#include "config.h"
#include "storyhelper.h"
#include "fightui.h"

#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
namespace prism {
	void setN3DSTextureLoadReserve(size_t tReserve);   // 3ds/texture_3ds.cpp
}
// What a stage's textures made at load leave free (of about 69 MB): the
// fighters' sounds need 44 MB free to be loaded at all.
#define N3DS_STAGE_LOAD_RESERVE (56 * 1024 * 1024)
#endif

using namespace std;

typedef struct {
	char mName[1024];
	char mDisplayName[1024];
	char mVersionDate[100];
	char mMugenVersion[100];
	char mAuthor[100];
} StageInfo;

typedef struct {
	Position2D mStartPosition;
	float mBoundLeft;
	float mBoundRight;
	float mBoundHigh;
	float mBoundLow;

	float mTension;
	float mTensionHigh;
	float mTensionLow;

	float mVerticalFollow;
	float mFloorTension;

	int mOverdrawHigh;
	int mOverdrawLow;
	int mCutHigh;
	int mCutLow;

	float mStartZoom;
	float mZoomOut;
	float mZoomIn;
	float mCurrentZoom;

} StageCamera;

typedef struct {
	Position2D mP1Start;
	Position2D mP2Start;

	int mP1Facing;
	int mP2Facing;

	float mLeftBound;
	float mRightBound;

} StagePlayerInfo;

typedef struct {
	float mScreenLeft;
	float mScreenRight;
} StageBound;

typedef struct {
	float mZOffset;
	int mHasZOffsetLink;
	int mZOffsetLink;
	int mAutoturn;
	int mResetBG;
	Vector2DI mLocalCoordinates;
	Vector2D mScale;

} StageStageInfo;

typedef struct {
	int mIntensity;
	Vector3DI mColor;
	float mScaleY;
	Vector2D mFadeRange;
	float mXShear;

} StageShadow;

typedef struct {
	int mReflect;
	int mIntensity;
} StageReflection;

typedef struct {
	char mBGMusic[1024];
	int mBGVolume;
} StageMusic;

typedef struct {
	std::string mSpritePath;
	int mDebugBG;
} StageBackgroundDefinition;

typedef enum {
	STAGE_BACKGROUND_STATIC,
	STAGE_BACKGROUND_ANIMATED,
	STAGE_BACKGROUND_PARALLAX,
} StageBackgroundType;

typedef struct {
	StageBackgroundType mType;
	Vector2DI mSpriteNo;
	int mLayerNo;
	Position2D mStart;
	Position2D mDelta;
	Vector2DI mTile;
	Vector2DI mTileSpacing;
	int mListPosition;
	BlendType mBlendType;
	Vector2D mAlpha;

	GeoRectangle2D mConstraintRectangle;
	Vector2D mConstraintRectangleDelta;
	Vector2D mVelocity;
	Vector3D mSinX;
	Vector3D mSinY;

	float mScaleStartY;
	float mScaleDeltaY;
	Vector2D mScaleStart;
	Vector2D mScaleDelta;

	Vector2DI mWidth;
	Vector2D mXScale;
	float mZoomDelta;
	int mPositionLink;

	int mActionNumber;
	int mID;
} StageBackgroundElement;

static struct {
	StageInfo mInfo;
	StageCamera mCamera;
	StagePlayerInfo mPlayerInfo;
	StageBound mBound;
	StageStageInfo mStageInfo;
	StageShadow mShadow;
	StageReflection mReflection;
	StageMusic mMusic;
	StageBackgroundDefinition mBackgroundDefinition;

	MugenSpriteFile mSprites;
	MugenAnimations mAnimations;

	int mIsCameraManual;
	char mDefinitionPath[1024];

	int mHasCustomMusicPath;
	char mCustomMusicPath[1024];

	float mZOffset;
} gStageData;

static void loadStageInfo(MugenDefScript* s) {
	getMugenDefStringOrDefault(gStageData.mInfo.mName, s, "info", "name", "");
	getMugenDefStringOrDefault(gStageData.mInfo.mDisplayName, s, "info", "displayname", gStageData.mInfo.mName);
	getMugenDefStringOrDefault(gStageData.mInfo.mVersionDate, s, "info", "versiondate", "1.0");
	getMugenDefStringOrDefault(gStageData.mInfo.mMugenVersion, s, "info", "mugenversion", "1.0");
	getMugenDefStringOrDefault(gStageData.mInfo.mAuthor, s, "info", "author", "John Doe");
}

static void loadStageCamera(MugenDefScript* s) {
	gStageData.mCamera.mStartPosition.x = getMugenDefFloatOrDefault(s, "camera", "startx", 0);
	gStageData.mCamera.mStartPosition.y = getMugenDefFloatOrDefault(s, "camera", "starty", 0);
	gStageData.mCamera.mBoundLeft = getMugenDefFloatOrDefault(s, "camera", "boundleft", 0);
	gStageData.mCamera.mBoundRight = getMugenDefFloatOrDefault(s, "camera", "boundright", 0);
	gStageData.mCamera.mBoundHigh = getMugenDefFloatOrDefault(s, "camera", "boundhigh", 0);
	gStageData.mCamera.mBoundLow = getMugenDefFloatOrDefault(s, "camera", "boundlow", 0);
	gStageData.mCamera.mTension = getMugenDefFloatOrDefault(s, "camera", "tension", 0);
	gStageData.mCamera.mTensionHigh = getMugenDefFloatOrDefault(s, "camera", "tensionhigh", 0);
	gStageData.mCamera.mTensionLow = getMugenDefFloatOrDefault(s, "camera", "tensionlow", 0);
	gStageData.mCamera.mVerticalFollow = getMugenDefFloatOrDefault(s, "camera", "verticalfollow", 0);
	gStageData.mCamera.mFloorTension = getMugenDefFloatOrDefault(s, "camera", "floortension", 0);
	gStageData.mCamera.mOverdrawHigh = getMugenDefIntegerOrDefault(s, "camera", "overdrawhigh", 0);
	gStageData.mCamera.mOverdrawLow = getMugenDefIntegerOrDefault(s, "camera", "overdrawlow", 0);
	gStageData.mCamera.mCutHigh = getMugenDefIntegerOrDefault(s, "camera", "cuthigh", 0);
	gStageData.mCamera.mCutLow = getMugenDefIntegerOrDefault(s, "camera", "cutlow", 0);
	gStageData.mCamera.mStartZoom = getMugenDefFloatOrDefault(s, "camera", "startzoom", 1);
	gStageData.mCamera.mZoomOut = getMugenDefFloatOrDefault(s, "camera", "zoomout", 1);
	gStageData.mCamera.mZoomIn = getMugenDefFloatOrDefault(s, "camera", "zoomin", 1);
	gStageData.mCamera.mStartZoom = std::max(gStageData.mCamera.mStartZoom, 1.0f);
	gStageData.mCamera.mCurrentZoom = gStageData.mCamera.mStartZoom;
}

static void loadStagePlayerInfo(MugenDefScript* s) {

	gStageData.mPlayerInfo.mP1Start.x = getMugenDefFloatOrDefault(s, "playerinfo", "p1startx", 0);
	gStageData.mPlayerInfo.mP1Start.y = getMugenDefFloatOrDefault(s, "playerinfo", "p1starty", 0);

	gStageData.mPlayerInfo.mP2Start.x = getMugenDefFloatOrDefault(s, "playerinfo", "p2startx", 0);
	gStageData.mPlayerInfo.mP2Start.y = getMugenDefFloatOrDefault(s, "playerinfo", "p2starty", 0);

	gStageData.mPlayerInfo.mP1Facing = getMugenDefIntegerOrDefault(s, "playerinfo", "p1facing", 0);
	gStageData.mPlayerInfo.mP2Facing = getMugenDefIntegerOrDefault(s, "playerinfo", "p2facing", 0);

	gStageData.mPlayerInfo.mLeftBound = getMugenDefFloatOrDefault(s, "playerinfo", "leftbound", 0);
	gStageData.mPlayerInfo.mRightBound = getMugenDefFloatOrDefault(s, "playerinfo", "rightbound", 0);
}

static void loadStageBound(MugenDefScript* s) {
	gStageData.mBound.mScreenLeft = getMugenDefFloatOrDefault(s, "bound", "screenleft", 15);
	gStageData.mBound.mScreenRight = getMugenDefFloatOrDefault(s, "bound", "screenright", 15);
}

// A stage wider than 4:3 (localcoord 1280x720): cut at its sides to fill the
// screen (the default), or shown whole as MUGEN 1.1 does in a 4:3 window,
// with black bands above and below (an option of the 3DS's pause menu).
static int gIsWideStageLetterboxed = 0;
static float gStageLetterboxOffsetY;   // in the stage's coordinates

void setDreamWideStageLetterboxed(int tIsLetterboxed)
{
	gIsWideStageLetterboxed = tIsLetterboxed;
}

int isDreamWideStageLetterboxed()
{
	return gIsWideStageLetterboxed;
}

static void sanitizeLocalCoordinates()
{
	gStageLetterboxOffsetY = 0;
	const auto& coordinates = gStageData.mStageInfo.mLocalCoordinates;
	if (gIsWideStageLetterboxed && coordinates.x * 3 > coordinates.y * 4)
	{
		// Its whole width on the screen: 4:3 by its height, the stage in
		// the middle of it.
		const int height = (coordinates.x * 3) / 4;
		gStageLetterboxOffsetY = (height - coordinates.y) / 2.0f;
		gStageData.mStageInfo.mLocalCoordinates.y = height;
	}
	else if ((gStageData.mStageInfo.mLocalCoordinates.y * 4) / 3 != gStageData.mStageInfo.mLocalCoordinates.x)
	{
		logWarningFormat("Unsupported coordinate system %d %d, adjusting width to 4:3 resolution", gStageData.mStageInfo.mLocalCoordinates.x, gStageData.mStageInfo.mLocalCoordinates.y);
		gStageData.mStageInfo.mLocalCoordinates.x = (gStageData.mStageInfo.mLocalCoordinates.y * 4) / 3;
	}
}

static void loadStageStageInfo(MugenDefScript* s) {
	gStageData.mStageInfo.mZOffset = getMugenDefFloatOrDefault(s, "stageinfo", "zoffset", 0);
	gStageData.mStageInfo.mHasZOffsetLink = isMugenDefNumberVariable(s, "stageinfo", "zoffsetlink");
	if (gStageData.mStageInfo.mHasZOffsetLink) {
		gStageData.mStageInfo.mZOffsetLink = getMugenDefIntegerOrDefault(s, "stageinfo", "zoffsetlink", 0);
	}
	gStageData.mStageInfo.mAutoturn = getMugenDefIntegerOrDefault(s, "stageinfo", "autoturn", 1);
	gStageData.mStageInfo.mResetBG = getMugenDefIntegerOrDefault(s, "stageinfo", "resetbg", 0);

	gStageData.mStageInfo.mLocalCoordinates = Vector2DI(320, 240);
	if(isMugenDefVector2DIVariable(s, "stageinfo", "localcoord")) {
		gStageData.mStageInfo.mLocalCoordinates = getMugenDefVector2DIOrDefault(s, "stageinfo", "localcoord", Vector2DI(320, 240));
	}
	else if (isMugenDefVariable(s, "stageinfo", "hires")) {
		const auto isHires = getMugenDefIntegerOrDefault(s, "stageinfo", "hires", 0);
		if(isHires)
		{
			gStageData.mStageInfo.mLocalCoordinates = Vector2DI(640, 480);
			gStageData.mStageInfo.mZOffset *= 2; // based on tekken vs street fighter sfxtk stages among others
			gStageData.mCamera.mFloorTension *= 2; // MUGEN 1.1 reads it in 320 wide units (Carnival's 90: the camera 38 up, not 88, for one 125 up)
		}
	}
	sanitizeLocalCoordinates();

	gStageData.mStageInfo.mScale.x = getMugenDefFloatOrDefault(s, "stageinfo", "xscale", 1);
	gStageData.mStageInfo.mScale.y = getMugenDefFloatOrDefault(s, "stageinfo", "yscale", 1);

	gStageData.mZOffset = gStageData.mStageInfo.mZOffset;
}

static void loadStageShadow(MugenDefScript* s) {
	gStageData.mShadow.mIntensity = getMugenDefIntegerOrDefault(s, "shadow", "intensity", 128);
	gStageData.mShadow.mColor = getMugenDefVectorIOrDefault(s, "shadow", "color", Vector3DI(0, 0, 0));
	gStageData.mShadow.mScaleY = getMugenDefFloatOrDefault(s, "shadow", "yscale", 1);
	gStageData.mShadow.mFadeRange = getMugenDefVector2DOrDefault(s, "shadow", "fade.range", Vector2D(-1001, -1000));
	if (gStageData.mShadow.mFadeRange.x >= gStageData.mShadow.mFadeRange.y) {
		gStageData.mShadow.mFadeRange = Vector2D(-1001, -1000);
	}
	gStageData.mShadow.mXShear = getMugenDefFloatOrDefault(s, "shadow", "xshear", 0);
}

static void loadStageReflection(MugenDefScript* s) {
	gStageData.mReflection.mReflect = getMugenDefIntegerOrDefault(s, "reflection", "reflect", 0);
	gStageData.mReflection.mIntensity = getMugenDefIntegerOrDefault(s, "reflection", "intensity", 0);
}

static void loadStageMusic(MugenDefScript* s) {
	getMugenDefStringOrDefault(gStageData.mMusic.mBGMusic, s, "music", "bgmusic", "");
	gStageData.mMusic.mBGVolume = getMugenDefIntegerOrDefault(s, "music", "bgvolume", 0);
}

static MugenDefScriptGroup* loadStageBackgroundDefinitionAndReturnGroup(const char* tPath, MugenDefScript* s) {
	MugenDefScriptGroup* bgdef;
	char name[100];
	if (stl_string_map_contains_array(s->mGroups, "bgdef")) {
		strcpy(name, "bgdef");
	}
	else {
		strcpy(name, "");
		logWarning("No background definition found. Defaulting to 0.");
		return NULL;
	}

	bgdef = &s->mGroups[name];

	gStageData.mBackgroundDefinition.mSpritePath = getSTLMugenDefStringOrDefault(s, name, "spr", "");
	gStageData.mBackgroundDefinition.mDebugBG = getMugenDefIntegerOrDefault(s, name, "debugbg", 0);
	const auto storyPath = getSTLMugenDefStringOrDefault(s, name, "story", "");
	if (!hasStoryHelper() && !storyPath.empty()) {
		char path[1024];
		getPathToFile(path, tPath);
		if (isFile(path + storyPath))
		{
			setStoryHelperPath(path + storyPath);
		}
		else {
			setStoryHelperPath(getDolmexicaAssetFolder() + storyPath);
		}
	}

	return bgdef;
}

static int isBackgroundElementGroup(MugenDefScriptGroup* tGroup) {
	return tGroup->mName[0] == 'b' && tGroup->mName[1] == 'g' && tGroup->mName[2] != 'c';
}

static void addBackgroundElementToStageHandler(StageBackgroundElement& e, MugenAnimation* tAnimation, int tOwnsAnimation, MugenSpriteFile* tSprites, const Vector2DI& tLocalCoordinates, const Vector2D& tGlobalScale) {
	const auto z = e.mListPosition*0.01f + e.mLayerNo * BACKGROUND_UPPER_BASE_Z;
	addDreamMugenStageHandlerAnimatedBackgroundElement(e.mStart.xyz(z), tAnimation, tOwnsAnimation, tSprites, e.mDelta, e.mTile, e.mTileSpacing, e.mBlendType, e.mAlpha, e.mConstraintRectangle, e.mConstraintRectangleDelta, e.mVelocity, e.mSinX, e.mSinY, e.mScaleStartY, e.mScaleDeltaY, e.mScaleStart, e.mScaleDelta, tGlobalScale, e.mLayerNo, e.mID, e.mType == STAGE_BACKGROUND_PARALLAX, e.mWidth, e.mXScale, e.mZoomDelta, e.mPositionLink, tLocalCoordinates);
}

static GeoRectangle2D getBackgroundElementWindow(MugenDefScriptGroup* tGroup, const Vector2DI& tLocalCoordinates) {
	GeoRectangle2D returnRectangle;
	if (isMugenDefGeoRectangle2DVariableAsGroup(tGroup, "maskwindow")) {
		returnRectangle = getMugenDefGeoRectangle2DOrDefaultAsGroup(tGroup, "maskwindow", GeoRectangle2D(-INF / 2, -INF / 2, INF, INF));
		returnRectangle.mTopLeft.x += tLocalCoordinates.x / 2.0f;
		returnRectangle.mBottomRight.x += tLocalCoordinates.x / 2.0f;
		returnRectangle.mTopLeft = returnRectangle.mTopLeft + Vector2D(1, 1);
		returnRectangle.mBottomRight = returnRectangle.mBottomRight - Vector2D(1, 1);
	}
	else {
		returnRectangle = getMugenDefGeoRectangle2DOrDefaultAsGroup(tGroup, "window", GeoRectangle2D(-INF / 2, -INF / 2, INF, INF));
		// [3DS] A window up to the screen's sides goes on to the sides of
		// the wider screen (Kung Fu Man's stage: the landscape behind the
		// windows, "window = 0,0, 319,239", had black sides).
		const float margin = getDreamScreenSideMargin(tLocalCoordinates.x);
		if (returnRectangle.mTopLeft.x <= 0) returnRectangle.mTopLeft.x -= margin;
		if (returnRectangle.mBottomRight.x >= tLocalCoordinates.x - 1) returnRectangle.mBottomRight.x += margin;
	}

	// Padding to avoid black lines when pixel not totally on screen
	returnRectangle.mTopLeft = returnRectangle.mTopLeft - Vector2D(1.0, 1.0);
	returnRectangle.mBottomRight = returnRectangle.mBottomRight + Vector2D(1.0, 1.0);
	return returnRectangle;
}

void loadBackgroundElementGroup(MugenDefScriptGroup* tGroup, int i, MugenSpriteFile* tSprites, MugenAnimations* tAnimations, const Vector2DI& tLocalCoordinates, const Vector2D& tGlobalScale) {
	StageBackgroundElement e;

	debugLog("Load background element.");
 	debugString(tName);

	auto type = getSTLMugenDefStringOrDefaultAsGroup(tGroup, "type", "unknown");
	turnStringLowercase(type);

	e.mSpriteNo = getMugenDefVector2DIOrDefaultAsGroup(tGroup, "spriteno", Vector2DI(0, 0));
	e.mLayerNo = getMugenDefIntegerOrDefaultAsGroup(tGroup, "layerno", 0);
	e.mStart = getMugenDefVector2DOrDefaultAsGroup(tGroup, "start", Vector2D(0, 0));
	e.mDelta = getMugenDefVector2DOrDefaultAsGroup(tGroup, "delta", Vector2D(1, 1));
	e.mTile = getMugenDefVector2DIOrDefaultAsGroup(tGroup, "tile", Vector2DI(0, 0));
	e.mTileSpacing = getMugenDefVector2DIOrDefaultAsGroup(tGroup, "tilespacing", Vector2DI(0, 0));
	e.mConstraintRectangle = getBackgroundElementWindow(tGroup, tLocalCoordinates);
	e.mConstraintRectangleDelta = getMugenDefVector2DOrDefaultAsGroup(tGroup, "windowdelta", Vector2D(0, 0));
	e.mVelocity = getMugenDefVector2DOrDefaultAsGroup(tGroup, "velocity", Vector2D(0, 0));
	e.mSinX = getMugenDefVectorOrDefaultAsGroup(tGroup, "sin.x", Vector3D(0, 0, 0));
	e.mSinY = getMugenDefVectorOrDefaultAsGroup(tGroup, "sin.y", Vector3D(0, 0, 0));
	e.mBlendType = getBackgroundBlendType(tGroup);
	e.mAlpha = getBackgroundAlphaVector(tGroup);

	e.mListPosition = i;

	e.mScaleStartY = getMugenDefFloatOrDefaultAsGroup(tGroup, "yscalestart", 100) / 100.0f;
	e.mScaleDeltaY = getMugenDefFloatOrDefaultAsGroup(tGroup, "yscaledelta", 0) / 100.0f;
	e.mScaleStart = getMugenDefVector2DOrDefaultAsGroup(tGroup, "scalestart", Vector2D(1, 1));
	e.mScaleDelta = getMugenDefVector2DOrDefaultAsGroup(tGroup, "scaledelta", Vector2D(0, 0));

	e.mZoomDelta = getMugenDefFloatOrDefaultAsGroup(tGroup, "zoomdelta", 1.0);
	e.mPositionLink = getMugenDefIntegerOrDefaultAsGroup(tGroup, "positionlink", 0);

	e.mID = getMugenDefIntegerOrDefaultAsGroup(tGroup, "id", -1);

	if (!strcmp("normal", type.c_str())) {
		e.mBlendType = handleBackgroundMask(tGroup, e.mBlendType);
		e.mType = STAGE_BACKGROUND_STATIC;
		e.mWidth = Vector2DI(1, 1);
		e.mXScale = Vector2D(1, 1);
		MugenAnimation* animation;
		if (hasMugenSprite(tSprites, e.mSpriteNo.x, e.mSpriteNo.y))
		{
			animation = createOneFrameMugenAnimationForSprite(e.mSpriteNo.x, e.mSpriteNo.y);
		}
		else {
			logWarningFormat("Unable to find sprite element %d %d for stage group", e.mSpriteNo.x, e.mSpriteNo.y);
			animation = NULL;
		}
		addBackgroundElementToStageHandler(e, animation, animation != NULL, tSprites, tLocalCoordinates, tGlobalScale);
	}
	else if (!strcmp("dummy", type.c_str())) {
		e.mBlendType = BLEND_TYPE_NORMAL;
		e.mType = STAGE_BACKGROUND_STATIC;
		e.mWidth = Vector2DI(1, 1);
		e.mXScale = Vector2D(1, 1);
		addBackgroundElementToStageHandler(e, NULL, 0, tSprites, tLocalCoordinates, tGlobalScale);
	}
	else if (!strcmp("parallax", type.c_str())) {
		e.mType = STAGE_BACKGROUND_PARALLAX;
		MugenAnimation* animation;
		int ownsAnimation;
		if (isMugenDefNumberVariableAsGroup(tGroup, "actionno")) {
			e.mActionNumber = getMugenDefIntegerOrDefaultAsGroup(tGroup, "actionno", -1);
			if (hasMugenAnimation(tAnimations, e.mActionNumber))
			{
				animation = getMugenAnimation(tAnimations, e.mActionNumber);
			}
			else {
				logWarningFormat("Unable to find animation %d for stage group", e.mActionNumber);
				animation = NULL;
			}
			ownsAnimation = 0;
		}
		else {
			if (hasMugenSprite(tSprites, e.mSpriteNo.x, e.mSpriteNo.y))
			{
				animation = createOneFrameMugenAnimationForSprite(e.mSpriteNo.x, e.mSpriteNo.y);
			}
			else {
				logWarningFormat("Unable to find sprite element %d %d for stage group", e.mSpriteNo.x, e.mSpriteNo.y);
				animation = NULL;
			}
			ownsAnimation = animation != NULL;
		}
		const auto spriteSize = animation ? getAnimationFirstElementSpriteSize(animation, tSprites) : Vector2DI(0, 0);
		e.mWidth = getMugenDefVector2DIOrDefaultAsGroup(tGroup, "width", Vector2DI(spriteSize.x, spriteSize.y));
		e.mXScale = getMugenDefVector2DOrDefaultAsGroup(tGroup, "xscale", Vector2D(1, 1));

		addBackgroundElementToStageHandler(e, animation, ownsAnimation, tSprites, tLocalCoordinates, tGlobalScale);
	}
	else if (!strcmp("anim", type.c_str())) {
		e.mType = STAGE_BACKGROUND_ANIMATED;
		e.mWidth = Vector2DI(1, 1);
		e.mXScale = Vector2D(1, 1);
		e.mActionNumber = getMugenDefIntegerOrDefaultAsGroup(tGroup, "actionno", -1);
		MugenAnimation* animation;
		if (hasMugenAnimation(tAnimations, e.mActionNumber))
		{
			animation = getMugenAnimation(tAnimations, e.mActionNumber);
		}
		else {
			logWarningFormat("Unable to find animation %d for stage group", e.mActionNumber);
			animation = NULL;
		}
		addBackgroundElementToStageHandler(e, animation, 0, tSprites, tLocalCoordinates, tGlobalScale);
	}
	else {
		logWarningFormat("Unknown type %s. Ignore.", type.c_str());
	}
}

static void loadBackgroundDefinitionGroup(MugenDefScriptGroup* tGroup, int i) {
	if (isBackgroundElementGroup(tGroup)) {
		loadBackgroundElementGroup(tGroup, i, &gStageData.mSprites, &gStageData.mAnimations, gStageData.mStageInfo.mLocalCoordinates, gStageData.mStageInfo.mScale);
	}
}

#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
// A big stage read smaller still against two big fighters (Abyss against
// Onslaught, 65 MB of sprites, on the MvC2 Circus Carnival: its 2105
// textures at half size let go and made again with the fighters', 5500
// in a minute; a third: 2900), when it is already read smaller (a
// texel no longer than one and a half of the screen's pixels).
static const size_t N3DS_HEAVY_STAGE_SPRITE_BYTES = 8 * 1024 * 1024;
#endif

static void loadStageTextures(char* tPath) {
	char path[1024];
	getPathToFile(path, tPath);
	char sffFile[1024];
	sprintf(sffFile, "%s%s", path, gStageData.mBackgroundDefinition.mSpritePath.c_str());
	if (!isFile(sffFile)) {
		sprintf(sffFile, "%s%s", getDolmexicaAssetFolder().c_str(), gStageData.mBackgroundDefinition.mSpritePath.c_str());
	}

	setMugenSpriteFileReaderToUsePalette(2);
#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
	// [3DS] A high resolution stage's sprites read as small as they are
	// drawn on the 240 lines of the screen (a 1280x720 one's a third: its
	// 3072x2100 background took 25 MB, the game closed for want of memory).
	int downscale = max(1, gStageData.mStageInfo.mLocalCoordinates.y / 240);
	if (downscale >= 2 && size_t(getFileSize(sffFile)) >= N3DS_HEAVY_STAGE_SPRITE_BYTES) {
		if (isN3DSHeavyFight()) {
			downscale++;
			logFormat("Stage sprites read %d times smaller: the fighters' sprite files take %u MB", downscale, unsigned(getN3DSFightersSpriteFileBytes() / (1024 * 1024)));
		}
	}
#ifndef __3DS__
	if (getenv("N3DS_SIM_STAGE_DOWNSCALE")) downscale = atoi(getenv("N3DS_SIM_STAGE_DOWNSCALE"));
#endif
	setMugenSpriteFileReaderDownscale(downscale);
	// The stage's textures made at load: at most what leaves the fighters
	// and their sounds N3DS_STAGE_LOAD_RESERVE; the rest made when first
	// drawn (and let go when another needs the room), as the fighters'. The
	// MvC2 Circus Carnival made its 3714 at load: 12 MB were left, the
	// fighters' sounds (loaded only above 44 MB free) all left out, no
	// voices, and the fighters' textures made again and again.
	setN3DSTextureLoadReserve(N3DS_STAGE_LOAD_RESERVE);
#endif
	gStageData.mSprites = loadMugenSpriteFileWithoutPalette(sffFile);
#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
	setN3DSTextureLoadReserve(0);
	setMugenSpriteFileReaderDownscale(1);
#endif
	setMugenSpriteFileReaderToNotUsePalette();
}

static void loadStageBackgroundDefinitionAndElements(char* tPath, MugenDefScript* s) {
	MugenDefScriptGroup* bgdef = loadStageBackgroundDefinitionAndReturnGroup(tPath, s);
	if (!bgdef) return;

	loadStageTextures(tPath);
	logg("stage: sprites read");

	int i = 0;
	MugenDefScriptGroup* cur = bgdef->mNext;
	while (cur != NULL) {
		logFormat("stage: group %d, %s", i, cur->mName.c_str());
		loadBackgroundDefinitionGroup(cur, i);
		i++;
		cur = cur->mNext;
	}
}

static void setStageCamera() {
	float boundLeft = gStageData.mCamera.mBoundLeft;
	float sizeX = gStageData.mCamera.mBoundRight - gStageData.mCamera.mBoundLeft;
	float sizeY = gStageData.mCamera.mBoundLow - gStageData.mCamera.mBoundHigh;
	// [3DS] A wider screen sees past the stage's edges where the camera
	// stops: it stops that much sooner (in the middle if the stage is narrow).
	const float margin = getDreamScreenSideMargin(gStageData.mStageInfo.mLocalCoordinates.x);
	boundLeft += margin;
	sizeX -= 2 * margin;
	if (sizeX < 0) {
		boundLeft += sizeX / 2;
		sizeX = 0;
	}
	// And sooner where a background stops covering the wider screen (Kung Fu
	// Man's stage: the landscape behind the windows).
	float coveredLeft, coveredRight;
	if (margin > 0 && getDreamMugenStageHandlerCoveredCameraRangeX(margin, &coveredLeft, &coveredRight)) {
		const float left = std::max(boundLeft, coveredLeft), right = std::min(boundLeft + sizeX, coveredRight);
		if (left <= right) {
			boundLeft = left;
			sizeX = right - left;
		}
	}
	setDreamMugenStageHandlerCameraRange(transformDreamCoordinatesGeoRectangle2D(GeoRectangle2D(boundLeft, gStageData.mCamera.mBoundHigh, sizeX, sizeY), gStageData.mStageInfo.mLocalCoordinates.x, getDreamMugenStageHandlerCameraCoordinateP()));
}

// The black bands above and below a wide stage shown whole: over the stage,
// its characters and effects, under the fight's bars and texts.
#define STAGE_LETTERBOX_Z 70
static AnimationHandlerElement* gStageLetterboxBands[2];

static void loadStageLetterboxBands() {
	gStageLetterboxBands[0] = gStageLetterboxBands[1] = NULL;
	if (gStageLetterboxOffsetY <= 0) return;
	const auto sz = getScreenSize();
	const float bandHeight = gStageLetterboxOffsetY * sz.y / float(gStageData.mStageInfo.mLocalCoordinates.y);
	const float margin = getDreamScreenSideMargin(sz.x);
	for (int i = 0; i < 2; i++) {
		const float y = i ? sz.y - bandHeight : 0.0f;
		gStageLetterboxBands[i] = playOneFrameAnimationLoop(Vector3D(-margin, y, STAGE_LETTERBOX_Z), getEmptyWhiteTextureReference());
		setAnimationSize(gStageLetterboxBands[i], Vector3D(sz.x + 2 * margin, bandHeight, 1), Vector3D(0, 0, 0));
		setAnimationColor(gStageLetterboxBands[i], 0, 0, 0);
	}
}

static void unloadStageLetterboxBands() {
	for (int i = 0; i < 2; i++) {
		if (gStageLetterboxBands[i] && isHandledAnimation(gStageLetterboxBands[i])) removeHandledAnimation(gStageLetterboxBands[i]);
		gStageLetterboxBands[i] = NULL;
	}
}

#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
static void startN3DSStagePicture();
#endif

static void loadStage(void* tData)
{
#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
	startN3DSStagePicture();
#endif
	(void)tData;
	setProfilingSectionMarkerCurrentFunction();
	instantiateActor(getDreamMugenStageHandler());
	instantiateActor(getBackgroundStateHandler());

	gStageData.mAnimations = loadMugenAnimationFile(gStageData.mDefinitionPath);

	MugenDefScript s; 
	loadMugenDefScript(&s, gStageData.mDefinitionPath);

	loadStageInfo(&s);
	loadStageCamera(&s);
	loadStagePlayerInfo(&s);
	loadStageBound(&s);
	loadStageStageInfo(&s);
	loadStageShadow(&s);
	loadStageReflection(&s);
	loadStageMusic(&s);
	logg("stage: settings read");
	const auto sz = getScreenSize();
	setDreamMugenStageHandlerCameraCoordinates(Vector2DI(sz.x, sz.y));

	setDreamMugenStageHandlerLetterboxOffsetY(transformDreamCoordinates(gStageLetterboxOffsetY, gStageData.mStageInfo.mLocalCoordinates.x, getDreamMugenStageHandlerCameraCoordinateP()));
	logg("stage: setting the camera");
	setStageCamera();
	loadStageBackgroundDefinitionAndElements(gStageData.mDefinitionPath, &s);
	logg("stage: backgrounds made");
	setStageCamera();   // [3DS] again, with the backgrounds (full width)
	gStageData.mIsCameraManual = 0;

	setBackgroundStatesFromScript(&s);
	logg("stage: background controllers made");

	unloadMugenDefScript(&s);
	resetDreamMugenStageHandlerCameraPosition();
	logg("stage: camera placed");
	loadStageLetterboxBands();
	logg("stage: loaded");
}

static void unloadStage(void* tData)
{
	(void)tData;
	setProfilingSectionMarkerCurrentFunction();
	unloadStageLetterboxBands();
	unloadMugenSpriteFile(&gStageData.mSprites);
	unloadMugenAnimationFile(&gStageData.mAnimations);
}

static void updateZOffset() {
	if (!gStageData.mStageInfo.mHasZOffsetLink) return;

	auto elements = getStageHandlerElementsWithID(gStageData.mStageInfo.mZOffsetLink);
	if (elements.empty()) return;
	// As in Ikemen (and MUGEN 1.1): the stage's zoffset moved by that
	// element's start and its offsets as it moves (its sin, its velocity),
	// not replaced by its position (Alpine Train's element 1 starts at y 0:
	// the players stood at the top of the screen, out of sight).
	const auto e = elements[0];
	gStageData.mZOffset = gStageData.mStageInfo.mZOffset + (e->mStart.y + e->mSinOffset.y + e->mSinOffsetInternal.y) * gStageData.mStageInfo.mScale.y;
}

static float getDreamCameraTargetPositionX(int tCoordinateP)
{
	auto p = *getDreamMugenStageHandlerCameraTargetPositionReference();
	p = transformDreamCoordinatesVector2D(p, getDreamMugenStageHandlerCameraCoordinateP(), tCoordinateP);
	return p.x;
}

// The players and helpers the camera follows this tick (their
// mIsCameraFollowing): the players, and helpers with ScreenBound's
// movecamera, as in MUGEN 1.1 and Ikemen.
static std::vector<DreamPlayer*> getCameraFollowedPlayers(int tAxis) {
	std::vector<DreamPlayer*> ret;
	const int amount = getTotalPlayerAmount();
	for (int i = 0; i < amount; i++) {
		DreamPlayer* p = getPlayerByIndex(i);
		if (!p || p->mIsDestroyed) continue;
		if (tAxis == 0 ? p->mIsCameraFollowing.x : p->mIsCameraFollowing.y) ret.push_back(p);
	}
	return ret;
}

static void updateCameraMovementX() {
	std::vector<float> xPositions;
	for (DreamPlayer* p : getCameraFollowedPlayers(0)) {
		xPositions.push_back(getPlayerPositionX(p, gStageData.mStageInfo.mLocalCoordinates.x));
	}
	if (xPositions.empty()) return;

	float minX = *std::min_element(xPositions.begin(), xPositions.end());
	float maxX = *std::max_element(xPositions.begin(), xPositions.end());
	minX -= gStageData.mStageInfo.mLocalCoordinates.x / 2;
	maxX -= gStageData.mStageInfo.mLocalCoordinates.x / 2;

	// The camera follows the players at MUGEN's screen's sides (see getDreamPlayfieldSideMargin).
	const int camCoord = gStageData.mStageInfo.mLocalCoordinates.x;
	float right = getDreamCameraTargetPositionX(camCoord) + camCoord / 2 + getDreamPlayfieldRightMargin(camCoord);
	float left = getDreamCameraTargetPositionX(camCoord) - camCoord / 2 - getDreamPlayfieldLeftMargin(camCoord);

	float lx = (left + gStageData.mCamera.mTension) - minX;
	float rx = maxX - (right - gStageData.mCamera.mTension);

	// One within the tension of a side: followed until the other is at
	// the other side's screenleft or screenright (as far as players go),
	// not only until that one is within the tension too. Measured in MUGEN
	// 1.1: walked back, Kung Fu Man got to the side with his foe standing
	// at the other (the camera stopped 45 pixels before here, the one
	// walking held at the side). Both within it: between them, as Ikemen.
	const float screenLeft = float(getDreamStageLeftEdgeMinimumPlayerDistance(camCoord));
	const float screenRight = float(getDreamStageRightEdgeMinimumPlayerDistance(camCoord));
	float delta = 0;
	if (lx > 0 && rx > 0) {
		delta = (rx - lx) / 2;
	}
	else if (rx > 0) {
		delta = max(0.0f, min(rx, minX - (left + screenLeft)));
	}
	else if (lx > 0) {
		delta = -max(0.0f, min(lx, (right - screenRight) - maxX));
	}
	if (delta == 0) return;
	delta = transformDreamCoordinates(delta, gStageData.mStageInfo.mLocalCoordinates.x, getDreamMugenStageHandlerCameraCoordinateP());
	addDreamMugenStageHandlerCameraPositionX(delta);
}

static void updateCameraMovementY() {
	std::vector<float> yPositions;
	for (DreamPlayer* p : getCameraFollowedPlayers(1)) {
		yPositions.push_back(getPlayerPositionY(p, getDreamMugenStageHandlerCameraCoordinateP()));
	}
	if (yPositions.empty()) return;

	const float mini = *std::min_element(yPositions.begin(), yPositions.end());

	// As MUGEN (and Ikemen): the highest player is followed only above the
	// floor tension (Kyouki's ultimate leaves its foe 125 up, invisible: on
	// Carnival, floor tension 90, the camera went 137 up instead of 38).
	const float floorTension = transformDreamCoordinates(gStageData.mCamera.mFloorTension, gStageData.mStageInfo.mLocalCoordinates.x, getDreamMugenStageHandlerCameraCoordinateP());
	const auto cameraY = min(0.0f, (mini + floorTension) * gStageData.mCamera.mVerticalFollow) + gStageData.mCamera.mStartPosition.y;
	setDreamMugenStageHandlerCameraPositionY(cameraY);
}

static void updateCameraZoom() {
	setDreamMugenStageHandlerCameraZoom(gStageData.mCamera.mCurrentZoom);
	gStageData.mCamera.mCurrentZoom = gStageData.mCamera.mStartZoom;
}

static void updateCameraActions() {
	if (gStageData.mIsCameraManual) return;

	updateCameraMovementX();
	updateCameraMovementY();
	updateCameraZoom();
}

#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
// [3DS] A picture of each stage for the select screen, taken in the first
// fight in it: a second after it starts (the fade in over, the camera in
// the middle), one frame drawn without the fighters and the bars, read
// small from the screen and kept in the SD card's cache.
static const int N3DS_STAGE_PICTURE_FRAME = 60;

static struct {
	int mIsWanted;
	int mFrames;
	int mIsAsked;
} gN3DSStagePicture;

std::string getDreamStagePicturePath(const char* tStageDefinitionPath)
{
#if defined(N3DS_TEXTURE_SIM) && !defined(__3DS__)
	const char* directory = getenv("N3DS_SIM_CACHE_DIR");
	if (!directory) return "";
	std::string folder = directory;
#else
	std::string folder = "sdmc:/3ds/dolmexica/cache";
#endif
	std::string path = tStageDefinitionPath ? tStageDefinitionPath : "";
	cleanPathSlashes(path);
	uint32_t hash = 2166136261u;
	for (const char c : path) hash = (hash ^ (uint8_t)c) * 16777619u;
	char name[64];
	snprintf(name, sizeof(name), "/%08lx.stp", (unsigned long)hash);
	return folder + name;
}

int loadDreamStagePictureTexture(const char* tStageDefinitionPath, TextureData* oTexture, Vector2DI* oSize)
{
	const std::string path = getDreamStagePicturePath(tStageDefinitionPath);
	FILE* file = path.empty() ? NULL : fopen(path.c_str(), "rb");
	if (!file) return 0;
	uint32_t header[3];
	std::vector<uint8_t> pixels;
	int isRead = fread(header, sizeof(header), 1, file) == 1 && header[0] == 0x31505453 && header[1] > 0 && header[2] > 0 && header[1] <= 512 && header[2] <= 512;
	if (isRead) {
		pixels.resize(size_t(header[1]) * header[2] * 4);
		isRead = fread(pixels.data(), 1, pixels.size(), file) == pixels.size();
	}
	fclose(file);
	if (!isRead) return 0;
	*oSize = Vector2DI(int(header[1]), int(header[2]));
	*oTexture = loadTextureFromARGB32Buffer(makeBuffer(pixels.data(), uint32_t(pixels.size())), oSize->x, oSize->y);
	return 1;
}

static void startN3DSStagePicture() {
	gN3DSStagePicture.mFrames = 0;
	gN3DSStagePicture.mIsAsked = 0;
	const std::string path = getDreamStagePicturePath(gStageData.mDefinitionPath);
	FILE* file = path.empty() ? NULL : fopen(path.c_str(), "rb");
	gN3DSStagePicture.mIsWanted = !path.empty() && !file;
	if (file) fclose(file);
}

static void updateN3DSStagePicture() {
	if (!gN3DSStagePicture.mIsWanted) return;
	gN3DSStagePicture.mFrames++;
	if (!gN3DSStagePicture.mIsAsked) {
		if (gN3DSStagePicture.mFrames < N3DS_STAGE_PICTURE_FRAME) return;
		setAllPlayersInvisibleForOneFrame();
		setDreamBarInvisibleForOneFrame();
		requestDrawingScreenPicture(0, DREAM_STAGE_PICTURE_WIDTH, DREAM_STAGE_PICTURE_HEIGHT);
		gN3DSStagePicture.mIsAsked = 1;
		return;
	}
	std::vector<uint8_t> picture;
	if (!getDrawingScreenPicture(0, &picture)) {
		if (gN3DSStagePicture.mFrames > N3DS_STAGE_PICTURE_FRAME + 10) gN3DSStagePicture.mIsWanted = 0;
		return;
	}
	gN3DSStagePicture.mIsWanted = 0;
	const std::string path = getDreamStagePicturePath(gStageData.mDefinitionPath);
	const std::string folder = path.substr(0, path.find_last_of('/'));
	mkdir(folder.c_str(), 0777);
	FILE* file = fopen(path.c_str(), "wb");
	if (!file) return;
	const uint32_t header[3] = { 0x31505453, DREAM_STAGE_PICTURE_WIDTH, DREAM_STAGE_PICTURE_HEIGHT };   // "STP1"
	const int isWritten = fwrite(header, sizeof(header), 1, file) == 1 && fwrite(picture.data(), 1, picture.size(), file) == picture.size();
	fclose(file);
	if (!isWritten) remove(path.c_str());
}
#endif

static void updateStage(void* tData) {
	(void)tData;
	setProfilingSectionMarkerCurrentFunction();
	updateZOffset();
	updateCameraActions();
#if defined(__3DS__) || defined(N3DS_TEXTURE_SIM)
	updateN3DSStagePicture();
#endif
}

ActorBlueprint getDreamStageBP() {
	return makeActorBlueprint(loadStage, unloadStage, updateStage);
}

const char* getDreamStageMugenDefinitionPath()
{
	return gStageData.mDefinitionPath;
}

void setDreamStageMugenDefinition(const char * tPath, const char* tCustomMusicPath)
{
	std::string sanitizedPath = tPath ? tPath : "";
	cleanPathSlashes(sanitizedPath);
	strcpy(gStageData.mDefinitionPath, sanitizedPath.c_str());
	strcpy(gStageData.mCustomMusicPath, tCustomMusicPath);
}

MugenAnimations * getStageAnimations()
{
	return &gStageData.mAnimations;
}

void playDreamStageMusic()
{
	if (isMugenBGMMusicPath(gStageData.mCustomMusicPath, gStageData.mDefinitionPath)) {
		playMugenBGMMusicPath(gStageData.mCustomMusicPath, gStageData.mDefinitionPath, 1);
	}
	else if (isMugenBGMMusicPath(gStageData.mMusic.mBGMusic, gStageData.mDefinitionPath)) {
		playMugenBGMMusicPath(gStageData.mMusic.mBGMusic, gStageData.mDefinitionPath, 1);
	}
}

float parseDreamCoordinatesToLocalCoordinateSystem(float tCoordinate, int tOtherCoordinateSystemAsP)
{
	int currentP = gStageData.mStageInfo.mLocalCoordinates.x; 
	float fac = currentP / (float)tOtherCoordinateSystemAsP;

	return tCoordinate*fac;
}

Position2D getDreamPlayerStartingPositionInCameraCoordinates(int i)
{
	Position2D ret;
	if (!i) ret = gStageData.mPlayerInfo.mP1Start;
	else ret = gStageData.mPlayerInfo.mP2Start;

	ret = ret + Vector2D(gStageData.mStageInfo.mLocalCoordinates.x / 2, 0);
	return ret * (getDreamMugenStageHandlerCameraCoordinateP() / (float)gStageData.mStageInfo.mLocalCoordinates.x);
}

Position2D getDreamCameraStartPosition(int tCoordinateP)
{
	return transformDreamCoordinatesVector2D(gStageData.mCamera.mStartPosition, getDreamStageCoordinateP(), tCoordinateP);
}

Position2D getDreamStageCoordinateSystemOffset(int tCoordinateP)
{
	const auto ret = Vector2D(0, gStageData.mZOffset);
	return ret * (tCoordinateP / (float)gStageData.mStageInfo.mLocalCoordinates.x);
}

int doesDreamPlayerStartFacingLeft(int i)
{
	if (!i) return gStageData.mPlayerInfo.mP1Facing == -1;
	else return gStageData.mPlayerInfo.mP2Facing == -1;
}

float getDreamCameraPositionX(int tCoordinateP)
{
	Position p = *getDreamMugenStageHandlerCameraPositionReference();
	p = transformDreamCoordinatesVector(p, getDreamMugenStageHandlerCameraCoordinateP(), tCoordinateP);

	return p.x;
}

float getDreamCameraPositionY(int tCoordinateP)
{
	Position p = *getDreamMugenStageHandlerCameraPositionReference();
	p.y += getDreamMugenStageHandlerLetterboxOffsetY();   // the camera's own (CameraPos), not the bands'
	p = transformDreamCoordinatesVector(p, getDreamMugenStageHandlerCameraCoordinateP(), tCoordinateP);

	return p.y;
}

float getDreamCameraZoom()
{
	return gStageData.mCamera.mCurrentZoom;
}

void setDreamStageZoomOneFrame(float tScale, const Position2D& tStagePos)
{
	// gStageData.mCamera.mCurrentZoom = std::min(std::max(tScale, gStageData.mCamera.mZoomOut), gStageData.mCamera.mZoomIn); // Mugen 1.1b doesn't respect the zoom limits, so Dolmexica doesn't either
	gStageData.mCamera.mCurrentZoom = std::max(tScale, 1.0f); // Mugen 1.1b only supports zooming in, so Dolmexica does too
	setDreamMugenStageHandlerCameraEffectPositionX(tStagePos.x + gStageData.mStageInfo.mLocalCoordinates.x / 2.0f); // Mugen 1.1b does not care about camera position, so Dolmexica doesn't either
	setDreamMugenStageHandlerCameraEffectPositionY(tStagePos.y + getDreamStageCoordinateSystemOffset(getDreamStageCoordinateP()).y);
	setDreamMugenStageHandlerCameraZoom(gStageData.mCamera.mCurrentZoom);
}

float getDreamScreenFactorFromCoordinateP(int tCoordinateP)
{
	return gStageData.mStageInfo.mLocalCoordinates.x / (float)tCoordinateP;
}

int getDreamStageCoordinateP()
{
	return gStageData.mStageInfo.mLocalCoordinates.x;
}

float getDreamStageLeftEdgeX(int tCoordinateP)
{
	const auto center = getDreamStageCenterOfScreenBasedOnPlayer(tCoordinateP);
	return center.x - (getDreamGameWidth(tCoordinateP) / 2);
}

float getDreamStageRightEdgeX(int tCoordinateP)
{
	const auto center = getDreamStageCenterOfScreenBasedOnPlayer(tCoordinateP);
	return center.x + (getDreamGameWidth(tCoordinateP) / 2);
}

float getDreamStageTopEdgeY(int tCoordinateP)
{
	return getDreamCameraPositionY(tCoordinateP);
}

float getDreamStageBottomEdgeY(int tCoordinateP)
{
	return getDreamCameraPositionY(tCoordinateP) + getDreamGameHeight(tCoordinateP);
}

float getDreamStageBoundLeft(int tCoordinateP)
{
	return transformDreamCoordinates(gStageData.mCamera.mBoundLeft, getDreamStageCoordinateP(), tCoordinateP);
}

float getDreamStageBoundRight(int tCoordinateP)
{
	return transformDreamCoordinates(gStageData.mCamera.mBoundRight + gStageData.mStageInfo.mLocalCoordinates.x, getDreamStageCoordinateP(), tCoordinateP);
}

float transformDreamCoordinates(float tVal, int tSrcP, int tDstP)
{
	if (tSrcP == tDstP) return tVal;
	return tVal * (tDstP / (float) tSrcP);
}

int transformDreamCoordinatesI(int tVal, int tSrcP, int tDstP)
{
	if (tSrcP == tDstP) return tVal;
	return int(tVal * (tDstP / (float)tSrcP));
}

Vector2D transformDreamCoordinatesVector2D(const Vector2D& tVal, int tSrcP, int tDstP)
{
	if (tSrcP == tDstP) return tVal;
	return tVal * (tDstP / (float)tSrcP);
}

Vector3D transformDreamCoordinatesVector(const Vector3D& tVal, int tSrcP, int tDstP)
{
	if (tSrcP == tDstP) return tVal;
	return vecScale(tVal, (tDstP / (float)tSrcP));
}

Vector2DI transformDreamCoordinatesVector2DI(const Vector2DI& tVal, int tSrcP, int tDstP)
{
	if (tSrcP == tDstP) return tVal;
	return vecScaleI2D(tVal, (tDstP / (float)tSrcP));
}

Vector3DI transformDreamCoordinatesVectorI(const Vector3DI& tVal, int tSrcP, int tDstP)
{
	if (tSrcP == tDstP) return tVal;
	return vecScaleI(tVal, (tDstP / (float)tSrcP));
}

Vector3D transformDreamCoordinatesVectorXY(const Vector3D& tVal, int tSrcP, int tDstP)
{
	if (tSrcP == tDstP) return tVal;
	return transformDreamCoordinatesVector2D(tVal.xy(), tSrcP, tDstP).xyz(tVal.z);
}

GeoRectangle2D transformDreamCoordinatesGeoRectangle2D(const GeoRectangle2D& tVal, int tSrcP, int tDstP)
{
	if (tSrcP == tDstP) return tVal;
	GeoRectangle2D ret;
	ret.mTopLeft = transformDreamCoordinatesVector2D(tVal.mTopLeft, tSrcP, tDstP);
	ret.mBottomRight = transformDreamCoordinatesVector2D(tVal.mBottomRight, tSrcP, tDstP);
	return ret;
}

float getDreamStageTopOfScreenBasedOnPlayer(int tCoordinateP)
{
	return getDreamCameraPositionY(tCoordinateP);
}

float getDreamStageTopOfScreenBasedOnPlayerInStageCoordinateOffset(int tCoordinateP)
{
	const auto stageOffset = getDreamStageCoordinateSystemOffset(tCoordinateP);
	return getDreamStageTopOfScreenBasedOnPlayer(tCoordinateP) - stageOffset.y;
}

float getDreamStageLeftOfScreenBasedOnPlayer(int tCoordinateP)
{
	Position p = *getDreamMugenStageHandlerCameraPositionReference();
	p = transformDreamCoordinatesVector(p, getDreamMugenStageHandlerCameraCoordinateP(), tCoordinateP);

	return p.x - getDreamScreenSideMargin(tCoordinateP);
}

float getDreamScreenSideMargin(int tCoordinateP)
{
#ifdef __3DS__
	return transformDreamCoordinates(getN3DSScreenSideMargin(), getScreenSize().x, tCoordinateP);
#elif defined(DOLMEXICA_TEST_SIDE_MARGIN)
	// (For trying the 3DS's full width on a PC.)
	return transformDreamCoordinates(DOLMEXICA_TEST_SIDE_MARGIN, getScreenSize().x, tCoordinateP);
#else
	(void)tCoordinateP;
	return 0;
#endif
}

// [3DS] The playfield's sides past the game's screen, in full width: none,
// as in MUGEN (the wider screen only shows more of the stage), except on a
// side where the camera stops, where MUGEN's own camera would have gone on
// to the stage's edge. The players went out to the wider screen's sides:
// Apocalypse, against a side, put his head where no one could reach it.
static float getDreamPlayfieldSideMargin(int tCoordinateP, int tIsRight)
{
	const float margin = getDreamScreenSideMargin(tCoordinateP);
	if (margin <= 0) return 0;
	const auto range = getDreamMugenStageHandlerCameraRange();
	const float x = getDreamMugenStageHandlerCameraPositionReference()->x;
	const int isPinned = tIsRight ? (x >= range.mBottomRight.x - 0.5f) : (x <= range.mTopLeft.x + 0.5f);
	return isPinned ? margin : 0;
}

float getDreamPlayfieldLeftMargin(int tCoordinateP) { return getDreamPlayfieldSideMargin(tCoordinateP, 0); }
float getDreamPlayfieldRightMargin(int tCoordinateP) { return getDreamPlayfieldSideMargin(tCoordinateP, 1); }

float getDreamStageLeftOfPlayfield(int tCoordinateP)
{
	return getDreamStageLeftOfScreenBasedOnPlayer(tCoordinateP) + getDreamScreenSideMargin(tCoordinateP) - getDreamPlayfieldLeftMargin(tCoordinateP);
}

float getDreamStageRightOfPlayfield(int tCoordinateP)
{
	return getDreamStageRightOfScreenBasedOnPlayer(tCoordinateP) - getDreamScreenSideMargin(tCoordinateP) + getDreamPlayfieldRightMargin(tCoordinateP);
}

float getDreamStageRightOfScreenBasedOnPlayer(int tCoordinateP)
{
	Position p = *getDreamMugenStageHandlerCameraPositionReference();
	p = transformDreamCoordinatesVector(p, getDreamMugenStageHandlerCameraCoordinateP(), tCoordinateP);
	float screenSize = transformDreamCoordinates(gStageData.mStageInfo.mLocalCoordinates.x, gStageData.mStageInfo.mLocalCoordinates.x, tCoordinateP);

	return p.x + screenSize + getDreamScreenSideMargin(tCoordinateP);
}

Position2D getDreamStageCenterOfScreenBasedOnPlayer(int tCoordinateP)
{
	auto ret = getDreamMugenStageHandlerCameraPositionReference()->xy();
	ret = ret + Vector2D(gStageData.mStageInfo.mLocalCoordinates.x / 2, 0);
	return ret * (tCoordinateP / (float)gStageData.mStageInfo.mLocalCoordinates.x);
}

int getDreamGameWidth(int tCoordinateP)
{
	return (int)transformDreamCoordinates(640, 640, tCoordinateP);
}

int getDreamGameHeight(int tCoordinateP)
{
	return (int)transformDreamCoordinates(480, 640, tCoordinateP);
}

int getDreamScreenWidth(int tCoordinateP)
{
	return int(getDreamGameWidth(tCoordinateP) * getDreamCameraZoom());
}

int getDreamScreenHeight(int tCoordinateP)
{
	return int(getDreamGameHeight(tCoordinateP) * getDreamCameraZoom());
}

char * getDreamStageAuthor()
{
	return gStageData.mInfo.mAuthor;
}

char * getDreamStageDisplayName()
{
	return gStageData.mInfo.mDisplayName;
}

char * getDreamStageName()
{
	return gStageData.mInfo.mName;
}

int getDreamStageLeftEdgeMinimumPlayerDistance(int tCoordinateP)
{
	return (int)transformDreamCoordinates(gStageData.mBound.mScreenLeft, getDreamStageCoordinateP(), tCoordinateP);
}

int getDreamStageRightEdgeMinimumPlayerDistance(int tCoordinateP)
{
	return (int)transformDreamCoordinates(gStageData.mBound.mScreenRight, getDreamStageCoordinateP(), tCoordinateP);
}

void setDreamStageCoordinates(const Vector2DI& tCoordinates)
{
	gStageData.mStageInfo.mLocalCoordinates = tCoordinates;
	gStageData.mZOffset = gStageData.mStageInfo.mZOffset = 0;
}

float getDreamStageShadowTransparency()
{
	return gStageData.mShadow.mIntensity / 255.0f;
}

Vector3D getDreamStageShadowColor()
{
	return Vector3D(gStageData.mShadow.mColor.x / 255.0f, gStageData.mShadow.mColor.y / 255.0f, gStageData.mShadow.mColor.z / 255.0f);
}

float getDreamStageShadowScaleY()
{
	return gStageData.mShadow.mScaleY;
}

static Vector2D getDreamStageShadowFadeRange(int tCoordinateP)
{
	return transformDreamCoordinatesVector2D(gStageData.mShadow.mFadeRange, getDreamStageCoordinateP(), tCoordinateP);
}

float getDreamStageReflectionTransparency()
{
	return gStageData.mReflection.mIntensity / 256.0f;
}

float getDreamStageShadowFadeRangeFactor(float tPosY, int tCoordinateP)
{
	auto fadeRange = getDreamStageShadowFadeRange(tCoordinateP);
	fadeRange = fadeRange * 0.5;
	if (tPosY <= fadeRange.x) {
		return 0;
	}
	else if (tPosY <= fadeRange.y) {
		return 1 - (((-tPosY) - (-fadeRange.y)) / ((-fadeRange.x) - (-fadeRange.y)));
	}
	else {
		return 1;
	}
}

void setDreamStageNoAutomaticCameraMovement()
{
	gStageData.mIsCameraManual = 1;
}

void setDreamStageAutomaticCameraMovement()
{
	gStageData.mIsCameraManual = 0;
}

BlendType getBackgroundBlendType(MugenDefScriptGroup* tGroup) {
	if (!isMugenDefStringVariableAsGroup(tGroup, "trans")) return BLEND_TYPE_NORMAL;

	BlendType ret;
	char* text = getAllocatedMugenDefStringVariableAsGroup(tGroup, "trans");
	turnStringLowercase(text);

	if (!strcmp("add", text) || !strcmp("addalpha", text) || !strcmp("add1", text)) {
		ret = BLEND_TYPE_ADDITION;
	}
	else if (!strcmp("sub", text)) {
		ret = BLEND_TYPE_SUBTRACTION;
	}
	else if (!strcmp("none", text)) {
		ret = BLEND_TYPE_NORMAL;
	}
	else {
		ret = BLEND_TYPE_NORMAL;
		logWarningFormat("Unknown transparency type %s. Default to normal.", text);
	}

	freeMemory(text);

	return ret;
}

BlendType handleBackgroundMask(MugenDefScriptGroup* tGroup, BlendType tBlendType) {
	const auto mask = getMugenDefIntegerOrDefaultAsGroup(tGroup, "mask", (tBlendType == BLEND_TYPE_NORMAL) ? 0 : 1);
	return (mask || tBlendType != BLEND_TYPE_NORMAL) ? tBlendType : BLEND_TYPE_ONE;
}

Vector2D getBackgroundAlphaVector(MugenDefScriptGroup* tGroup)
{
	const auto text = getSTLMugenDefStringOrDefaultAsGroup(tGroup, "alpha", "256 , 256");

	const auto commaPos = text.find(',');
	std::string t1 = text.substr(0, commaPos);
	std::string t2;
	if (commaPos != text.npos) {
		t2 = text.substr(commaPos + 1, text.npos);
	}

	Vector2D ret;
	if (t1 == "") ret.x = 1.0f;
	else ret.x = (float)atof(t1.c_str()) / 256.0f;
	if (t2 == "") ret.y = 1.0f;
	else ret.y = (float)atof(t2.c_str()) / 256.0f;
	return ret;
}

static void resetStage()
{
	resetDreamMugenStageHandler();
	resetBackgroundStateHandler();
}

void resetStageIfNotResetForRound()
{
	if (gStageData.mStageInfo.mResetBG) return;
	resetStage();
}

void resetStageForRound()
{
	if (!gStageData.mStageInfo.mResetBG) return;
	resetStage();
}