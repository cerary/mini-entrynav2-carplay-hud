#ifndef CARPLAY_HUD_APP_IDS_HPP
#define CARPLAY_HUD_APP_IDS_HPP

// Single source of truth shared between C++ runtime (carplay_hud_app.cpp)
// and RHMI resource generator (toolchain/hud_app_resources.py).
// Plugin coexistence allocation on MINI F56 EntryNav2:
//   EntryAad      : connector=210, focus=32752, weight=200, image=55001
//   JCW Gauge     : connector=211, focus=32751, weight=210, image=56001
//   CarPlayHudApp : connector=213, focus=32754, weight=215, image=57001

namespace chud {

enum StateIds {
    kStateMain    = 10,
    kStateContent = 11,
    kStateColors  = 12,
    kStateLayout  = 13,
    kStateStatus  = 14
};

enum ActionIds {
    kActOpenMain      = 100,
    kActOpenContent   = 111,
    kActOpenColors    = 112,
    kActOpenLayout    = 113,
    kActOpenStatus    = 114,

    kActToggleEnabled = 201,
    kActPreview5s     = 202,

    kActToggleLanes   = 211,
    kActToggleStreet  = 212,
    kActToggleDist    = 213,
    kActToggleYield   = 214,
    kActToggleAscii   = 215,
    kActPreviewContent = 216,

    kActCyclePriPreset = 221,
    kActStepPriPalette = 222,
    kActCycleDimColor  = 223,
    kActToggleArcCompat = 224,
    kActPreviewColors  = 226,

    kActLayoutComposite = 231,
    kActLayoutSplit     = 232,
    kActLayoutMinimal   = 233,
    kActPreviewLayout   = 236,

    kActRefreshStatus = 241,
    kActResetHud      = 242,
    kActResetDefaults = 243
};

enum BoolModelIds {
    kModelEnabled       = 301,
    kModelShowLanes     = 311,
    kModelShowStreet    = 312,
    kModelShowDistance  = 313,
    kModelOemYield      = 314,
    kModelForceAscii    = 315,
    kModelArcCompat     = 324,
    kModelLayComposite  = 331,
    kModelLaySplit      = 332,
    kModelLayMinimal    = 333
};

enum TextModelIds {
    kModelTitleApp      = 400,
    kModelLblEnabled    = 401,
    kModelBtnPreview    = 402,
    kModelBtnContent    = 403,
    kModelBtnColors     = 404,
    kModelBtnLayout     = 405,
    kModelBtnStatus     = 406,
    kModelMainStatus    = 407,

    kModelLblLanes      = 411,
    kModelLblStreet     = 412,
    kModelLblDistance   = 413,
    kModelLblOemYield   = 414,
    kModelLblForceAscii = 415,

    kModelBtnPriPreset  = 421,
    kModelBtnPriStep    = 422,
    kModelBtnDimColor   = 423,
    kModelLblArcCompat  = 424,
    kModelColorHint     = 425,

    kModelLblLayComp    = 431,
    kModelLblLaySplit   = 432,
    kModelLblLayMin     = 433,

    kModelStBridge      = 441,
    kModelStYield       = 442,
    kModelBtnRefresh    = 443,
    kModelBtnResetHud   = 444,
    kModelBtnResetDef   = 445,
    kModelLblVersion    = 446
};

enum DataModelIds {
    kModelDataHud       = 501,
    kModelDataRgd       = 502
};

enum TextIds {
    kTidAppTitle        = 1,
    kTidEnabled         = 10,
    kTidPreviewIdle     = 11,
    kTidPreviewRunning  = 12,
    kTidMenuContent     = 13,
    kTidMenuColors      = 14,
    kTidMenuLayout      = 15,
    kTidMenuStatus      = 16,

    kTidMainOnline      = 20,
    kTidMainOffline     = 21,
    kTidMainDisabled    = 22,
    kTidMainYielding    = 23,

    kTidShowLanes       = 30,
    kTidShowStreet      = 31,
    kTidShowDistance    = 32,
    kTidOemYield        = 33,
    kTidForceAscii      = 34,

    kTidArcCompat       = 40,
    kTidColorHint       = 41,

    kTidLayComposite    = 50,
    kTidLaySplit        = 51,
    kTidLayMinimal      = 52,

    kTidStOnlineOpen    = 60,
    kTidStOnlineIdle    = 61,
    kTidStOffline       = 62,
    kTidStYieldActive   = 63,
    kTidStYieldArmed    = 64,
    kTidStYieldStandby  = 65,
    kTidStYieldOff      = 66,
    kTidBtnRefresh      = 67,
    kTidBtnResetHud     = 68,
    kTidBtnResetDef     = 69,
    kTidVersion         = 70,

    // Primary color preset button labels (100 + color index 2..11)
    kTidPriPresetBase   = 100, // 102..111
    // Primary color step button labels (120 + color index 2..11)
    kTidPriStepBase     = 120, // 122..131
    // Dim color labels (140 + color index 0 or 2..11)
    kTidDimBase         = 140  // 140 (hide), 142..151
};

} // namespace chud

#endif // CARPLAY_HUD_APP_IDS_HPP
