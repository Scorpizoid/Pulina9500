// PulinaView.cpp
// The whole UI in one control: tabs on top (#pulina, Highlightit, private chats),
// the chat grouped the way Pulina does it, and the edit line at the bottom. The
// people list, the reaction palette and the welcome / rules screen are drawn over
// it. The chat is laid out from the newest line back, only as far as it is shown.

#include <e32math.h>
#include <eikenv.h>
#include <eikedwin.h>
#include <eikbtgpc.h>
#include <eikmenup.h>
#include <f32file.h>
#include <fbs.h>
#include <utf.h>

#include "Pulina.h"
#include "Pulina.hrh"

const TInt KGap = 6;
const TInt KPeopleW = 190;
const TInt KSmallerBy = 2;          // the chat's font against the system's, by default
const TInt KFontMin = 8;
const TInt KFontMax = 20;
const TInt KTopicLines = 4;         // of the topic, at the top of the people list
const TInt KActivityMax = 120;
const TInt KPalette = 10;           // emoji 1..10 of emoji_tab.h: Pulina's quick reactions first
const TInt KEditMax = 500;
const TInt KRulesIndent = 16;
const TInt KPort = 6667;

_LIT(KHost, "irc.quakenet.org");
_LIT(KIniName, "pulina.ini");
_LIT(KRulesName, "rules.txt");
_LIT(KEmojiName, "emoji.dat");
_LIT(KNickCmd, "/nick ");

// Paragraph styles of rules.txt
enum { ERulesHeading, ERulesTitle, ERulesBody, ERulesLink };

// ===========================================================================
// The core's host: memory, and lines out to the socket
// ===========================================================================

static void* CoreAlloc(void* /*aCtx*/, int aSize)
    {
    TAny* p = User::Alloc(aSize);       // 7.0s has no User::AllocZ; the core wants zeroes
    if (p)
        Mem::FillZ(p, aSize);
    return p;
    }

static void CoreFree(void* /*aCtx*/, void* aPtr)
    {
    User::Free(aPtr);
    }

static void CoreSend(void* aCtx, const char* aLine, int aLen)
    {
    ((CPulinaView*)aCtx)->SendRaw(aLine, aLen);
    }

// Local seconds since 1.1.2000, the core's clock
static pu_time Now()
    {
    TTime now;
    now.HomeTime();
    TTime base(TDateTime(2000, EJanuary, 0, 0, 0, 0, 0));
    TTimeIntervalSeconds secs;
    if (now.SecondsFrom(base, secs) != KErrNone)
        return 0;
    return (pu_time)secs.Int();
    }

static void ErrorText(TDes& aOut, TInt aErr)
    {
    switch (aErr)
        {
    case KErrEof:
        aOut = _L("palvelin sulki yhteyden");
        break;
    case KErrTimedOut:
        aOut = _L("aikakatkaisu");
        break;
    case KErrCouldNotConnect:
        aOut = _L("palvelimeen ei saatu yhteytt\xE4");
        break;
    case KErrNotFound:
    case -5120:         // KErrDndNameNotFound
        aOut = _L("nime\xE4 ei l\xF6ytynyt");
        break;
    case -191:          // KErrHostUnreach
        aOut = _L("verkko ei tavoita palvelinta");
        break;
    case KErrNotReady:
        aOut = _L("verkko ei ole valmis");
        break;
    case KErrCancel:
        aOut = _L("peruttu");
        break;
    default:
        aOut.Format(_L("virhe %d"), aErr);
        break;
        }
    }

// ===========================================================================
// Construction, configuration, emoji, theme
// ===========================================================================

CPulinaView* CPulinaView::NewL(const TRect& aRect, const TDesC& aAppDir)
    {
    CPulinaView* self = new(ELeave) CPulinaView;
    CleanupStack::PushL(self);
    self->ConstructL(aRect, aAppDir);
    CleanupStack::Pop(self);
    return self;
    }

void CPulinaView::ConstructL(const TRect& aRect, const TDesC& aAppDir)
    {
    iAppDir = aAppDir;
    CreateWindowL();
    iFont = CEikonEnv::Static()->NormalFont();
    iPool = HBufC::NewL(4096);

    iCore = (pu_state*)User::AllocL(sizeof(pu_state));
    Mem::FillZ(iCore, sizeof(pu_state));
    pu_host host;
    host.ctx = this;
    host.alloc = CoreAlloc;
    host.free = CoreFree;
    host.send = CoreSend;
    pu_init(iCore, &host, "#pulina");

    iConn = CPulinaConn::NewL(*this);
    iConn->SetServerL(KHost, KPort);
    iHistory = CPulinaHistory::NewL(*this, iAppDir);

    iEditor = new(ELeave) CEikEdwin;
    iEditor->SetContainerWindowL(*this);
    iEditor->ConstructL(CEikEdwin::ENoAutoSelection | CEikEdwin::EJustAutoCurEnd, 0, KEditMax, 1);

    iForeground = ETrue;
    LoadConfigL();
    SetTheme(iTheme.iLight);
    // The chat's font: by default two pixels smaller than the system's, so nicks fit
    ListFontsL();
    SetFontL(FontChoiceFor(iFontPx > 0 ? iFontPx :
                           CEikonEnv::Static()->NormalFont()->HeightInPixels() - KSmallerBy));
    LoadRulesL();
    TRAPD(err, LoadEmojiL());   // without emoji.dat the emoji show as text
    (void)err;
    iStatus = _L("Ei yhteytt\xE4");
    SetRect(aRect);
    ActivateL();
    if (iNick.Length() > 0 && iRulesAccepted)
        {
        SetModeL(EModeChat);
        Connect();
        }
    else
        SetModeL(EModeWelcome);
    }

CPulinaView::~CPulinaView()
    {
    delete iHistory;        // stops PulinaTls.exe if it still runs
    delete iConn;
    delete iEditor;
    if (iCore)
        {
        pu_free(iCore);
        User::Free(iCore);
        }
    User::Free(iRows);
    iRowInfo.Close();
    iDisp.Close();
    delete iPool;
    iPeople.Close();
    delete iEmojiData;
    for (TInt i = 0; i < EEmojiBgCount; i++)
        delete iEmojiStrip[i];
    iEmojiTextW.Close();
    delete iRules;
    iRulesLines.Close();
    if (iOwnFont)
        CCoeEnv::Static()->ScreenDevice()->ReleaseFont(iOwnFont);
    iFontChoices.Close();
    }

// A spec for the system font's typeface or SwissA (the TrueType font that scales),
// aPixels high
TFontSpec CPulinaView::FontSpec(TBool aSwiss, TInt aPixels) const
    {
    TFontSpec spec = CEikonEnv::Static()->NormalFont()->FontSpecInTwips();
    if (aSwiss)
        spec = TFontSpec(_L("SwissA"), aPixels);
    spec.iHeight = aPixels;
    return spec;
    }

// The sizes there really are. The system font's typeface is bitmap fonts in a few
// sizes, and the font store answers with the biggest one not taller than asked, so
// asking "a pixel bigger" often gives the same font back. Ask both typefaces for
// every height once, keep one font per height that came back (the system's first),
// and step through that list.
void CPulinaView::ListFontsL()
    {
    CWsScreenDevice* dev = CCoeEnv::Static()->ScreenDevice();
    iFontChoices.Reset();
    for (TInt swiss = 0; swiss < 2; swiss++)
        for (TInt px = KFontMin; px <= KFontMax; px++)
            {
            CFont* font = NULL;
            if (dev->GetNearestFontInPixels(font, FontSpec(swiss, px)) != KErrNone)
                continue;
            TInt h = font->HeightInPixels();
            dev->ReleaseFont(font);
            if (h < KFontMin || h > KFontMax)
                continue;
            TInt i = 0;
            while (i < iFontChoices.Count() && iFontChoices[i].iHeight < h)
                i++;
            if (i < iFontChoices.Count() && iFontChoices[i].iHeight == h)
                continue;
            TFontChoice choice;
            choice.iHeight = h;
            choice.iRequest = px;
            choice.iSwiss = swiss;
            User::LeaveIfError(iFontChoices.Insert(choice, i));
            }
    }

// The size used at start: fontsize= from pulina.ini, else two pixels under the
// system font; the biggest there is that is not taller, else the smallest
TInt CPulinaView::FontChoiceFor(TInt aHeight) const
    {
    TInt pick = 0;
    for (TInt i = 0; i < iFontChoices.Count(); i++)
        if (iFontChoices[i].iHeight <= aHeight)
            pick = i;
    return pick;
    }

void CPulinaView::SetFontL(TInt aChoice)
    {
    CWsScreenDevice* dev = CCoeEnv::Static()->ScreenDevice();
    CFont* font = NULL;
    if (aChoice >= 0 && aChoice < iFontChoices.Count())
        {
        const TFontChoice& choice = iFontChoices[aChoice];
        User::LeaveIfError(dev->GetNearestFontInPixels(font, FontSpec(choice.iSwiss, choice.iRequest)));
        iFontChoice = aChoice;
        }
    if (iOwnFont)
        dev->ReleaseFont(iOwnFont);
    iOwnFont = font;
    iFont = font ? font : CEikonEnv::Static()->NormalFont();

    iLineH = iFont->HeightInPixels() + 2;
    iAscent = iFont->AscentInPixels();
    for (TInt c = 0; c < 256; c++)
        iCharW[c] = (TInt16)iFont->CharWidthInPixels((TChar)c);
    iTimeW = iFont->TextWidthInPixels(_L("00:00")) + 4;
    // About twelve letters: most of #pulina's nicks; longer ones push the text along
    iNickW = 12 * iFont->CharWidthInPixels('n') + 2;
    iTextX = iTimeW + iNickW + KGap;
    iEmojiTextW.Reset();
    for (TInt e = 0; e < pu_emoji_count(); e++)
        {
        TBuf<16> fallback;
        fallback.Copy(TPtrC8((const TUint8*)pu_emoji_fallback(e)));
        User::LeaveIfError(iEmojiTextW.Append(iFont->TextWidthInPixels(fallback) + 2));
        }
    if (iEmojiData)
        {
        iEmojiSize = Min(iEmojiSrc, iFont->HeightInPixels());
        TRAPD(err, MakeEmojiStripsL());
        (void)err;
        }
    if (iEditor && IsActivated())
        SizeChanged();
    }

// Menu: the next size up or down in the list of sizes there are
void CPulinaView::ChangeFontL(TInt aDirection)
    {
    TInt next = iFontChoice + aDirection;
    if (next < 0 || next >= iFontChoices.Count())
        {
        CEikonEnv::Static()->InfoMsg(aDirection < 0 ? _L("Pienint\xE4 kokoa") : _L("Suurinta kokoa"));
        return;
        }
    SetFontL(next);
    iFontPx = iFont->HeightInPixels();
    TRAPD(err, SaveConfigL());
    (void)err;
    TBuf<40> info;
    info.Format(_L("Tekstin koko %d px"), iFontPx);
    CEikonEnv::Static()->InfoMsg(info);
    DrawDeferred();
    }

// pulina.ini next to the app: nick=, rules=1, theme=light, and optionally quser= / qpass=
// for signing in to QuakeNet's Q
void CPulinaView::LoadConfigL()
    {
    RFs& fs = CEikonEnv::Static()->FsSession();
    TFileName path(iAppDir);
    path.Append(KIniName);
    RFile file;
    if (file.Open(fs, path, EFileRead) != KErrNone)
        return;
    TBuf8<512> data;
    file.Read(data);
    file.Close();

    TPtrC8 rest(data);
    while (rest.Length() > 0)
        {
        TInt nl = rest.Locate('\n');
        TPtrC8 line = nl >= 0 ? rest.Left(nl) : rest;
        rest.Set(nl >= 0 ? rest.Mid(nl + 1) : TPtrC8());
        TInt eq = line.Locate('=');
        if (eq <= 0)
            continue;
        TPtrC8 name = line.Left(eq);
        TBuf8<100> value;
        value.Copy(line.Mid(eq + 1).Left(100));
        value.Trim();
        if (name == _L8("nick"))
            iNick = value.Left(PU_NICK - 1);
        else if (name == _L8("rules"))
            iRulesAccepted = value == _L8("1");
        else if (name == _L8("theme"))
            iTheme.iLight = value == _L8("light");
        else if (name == _L8("fontsize"))
            {
            TLex8 lex(value);
            lex.Val(iFontPx);
            }
        else if (name == _L8("quser"))
            iQUser = value.Left(PU_NICK - 1);
        else if (name == _L8("qpass"))
            iQPass = value.Left(63);
        }
    if (iNick.Length() > 0)
        pu_set_nick(iCore, (const char*)iNick.PtrZ());
    Mem::Copy(iCore->quser, iQUser.PtrZ(), iQUser.Length() + 1);
    Mem::Copy(iCore->qpass, iQPass.PtrZ(), iQPass.Length() + 1);
    }

void CPulinaView::SaveConfigL()
    {
    TBuf8<256> data;
    data.Append(_L8("nick="));
    data.Append(iNick);
    data.Append(_L8("\r\nrules="));
    data.Append(iRulesAccepted ? _L8("1") : _L8("0"));
    data.Append(_L8("\r\ntheme="));
    data.Append(iTheme.iLight ? _L8("light") : _L8("dark"));
    if (iFontPx > 0)
        {
        data.Append(_L8("\r\nfontsize="));
        data.AppendNum(iFontPx);
        }
    if (iQUser.Length() > 0)
        {
        data.Append(_L8("\r\nquser="));
        data.Append(iQUser);
        data.Append(_L8("\r\nqpass="));
        data.Append(iQPass);
        }
    data.Append(_L8("\r\n"));
    RFs& fs = CEikonEnv::Static()->FsSession();
    TFileName path(iAppDir);
    path.Append(KIniName);
    RFile file;
    User::LeaveIfError(file.Replace(fs, path, EFileWrite));
    TInt err = file.Write(data);
    file.Close();
    User::LeaveIfError(err);
    }

void CPulinaView::LoadRulesL()
    {
    RFs& fs = CEikonEnv::Static()->FsSession();
    TFileName path(iAppDir);
    path.Append(KRulesName);
    RFile file;
    if (file.Open(fs, path, EFileRead) == KErrNone)
        {
        TInt size = 0;
        file.Size(size);
        HBufC8* data = HBufC8::NewLC(Min(size, 32768));
        TPtr8 p = data->Des();
        file.Read(p);
        file.Close();
        iRules = CnvUtfConverter::ConvertToUnicodeFromUtf8L(*data);
        CleanupStack::PopAndDestroy(data);
        }
    else
        iRules = _L("# Pulinan s\xE4\xE4nn\xF6t\n@ https://www.pulina.fi/saannot/").AllocL();
    }

// emoji.dat (tools\make_emoji.py): "PEMO", version 1, size, count (u16), then the
// pictures as RGBA. They are blended onto each background once, into strips.
void CPulinaView::LoadEmojiL()
    {
    RFs& fs = CEikonEnv::Static()->FsSession();
    TFileName path(iAppDir);
    path.Append(KEmojiName);
    RFile file;
    User::LeaveIfError(file.Open(fs, path, EFileRead));
    CleanupClosePushL(file);
    TInt size = 0;
    User::LeaveIfError(file.Size(size));
    if (size < 8)
        User::Leave(KErrCorrupt);
    HBufC8* data = HBufC8::NewLC(size);
    TPtr8 p = data->Des();
    User::LeaveIfError(file.Read(p));
    if (p.Length() < 8 || p.Left(4) != _L8("PEMO") || p[4] != 1)
        User::Leave(KErrCorrupt);
    TInt px = p[5];
    TInt count = p[6] | (p[7] << 8);
    if (px < 4 || px > 32 || count < 1 || 8 + count * px * px * 4 > p.Length())
        User::Leave(KErrCorrupt);
    CleanupStack::Pop(data);
    CleanupStack::PopAndDestroy(&file);
    iEmojiData = data;
    iEmojiSrc = px;
    iEmojiSize = Min(px, iFont->HeightInPixels());     // as tall as the text
    iEmojiCount = Min(count, pu_emoji_count());
    MakeEmojiStripsL();
    }

// The pictures shrunk from iEmojiSrc to iEmojiSize pixels (each target pixel the
// average of the source pixels it covers) and blended onto each background
void CPulinaView::MakeEmojiStripsL()
    {
    if (!iEmojiData)
        return;
    const TUint8* src = iEmojiData->Ptr() + 8;
    const TInt sp = iEmojiSrc;
    const TInt px = iEmojiSize;
    const TInt w = iEmojiCount * px;
    for (TInt bg = 0; bg < EEmojiBgCount; bg++)
        {
        TRgb back = bg == EEmojiBgSel ? iTheme.iSelBg : bg == EEmojiBgMention ? iTheme.iMentionBg :
                    bg == EEmojiBgRaised ? iTheme.iRaised : iTheme.iBg;
        CFbsBitmap* bmp = new(ELeave) CFbsBitmap;
        CleanupStack::PushL(bmp);
        User::LeaveIfError(bmp->Create(TSize(w, px), EColor64K));
        TInt stride = CFbsBitmap::ScanLineLength(w, EColor64K);
        HBufC8* line = HBufC8::NewLC(stride);
        TPtr8 lp = line->Des();
        lp.SetLength(stride);
        lp.FillZ();
        for (TInt y = 0; y < px; y++)
            {
            const TInt sy0 = y * sp / px, sy1 = Max(sy0 + 1, (y + 1) * sp / px);
            for (TInt e = 0; e < iEmojiCount; e++)
                {
                const TUint8* pic = src + e * sp * sp * 4;
                for (TInt x = 0; x < px; x++)
                    {
                    const TInt sx0 = x * sp / px, sx1 = Max(sx0 + 1, (x + 1) * sp / px);
                    TInt sa = 0, sr = 0, sg = 0, sb = 0, n = 0;
                    for (TInt yy = sy0; yy < sy1; yy++)
                        for (TInt xx = sx0; xx < sx1; xx++)
                            {
                            const TUint8* s = pic + (yy * sp + xx) * 4;
                            sa += s[3];
                            sr += s[0] * s[3];      // colour weighted by its alpha
                            sg += s[1] * s[3];
                            sb += s[2] * s[3];
                            n++;
                            }
                    TInt a = sa / n;
                    TInt r = (sr / n + back.Red() * (255 - a)) / 255;
                    TInt g = (sg / n + back.Green() * (255 - a)) / 255;
                    TInt b = (sb / n + back.Blue() * (255 - a)) / 255;
                    TUint16 c = (TUint16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
                    TInt at = (e * px + x) * 2;
                    lp[at] = (TUint8)c;
                    lp[at + 1] = (TUint8)(c >> 8);
                    }
                }
            bmp->SetScanLine(lp, y);
            }
        CleanupStack::PopAndDestroy(line);
        CleanupStack::Pop(bmp);
        delete iEmojiStrip[bg];
        iEmojiStrip[bg] = bmp;
        }
    }

// pulina.fi's night blue and neon green (pulina-app ui/brand.css), or a light look
void CPulinaView::SetTheme(TBool aLight)
    {
    iTheme.iLight = aLight;
    if (!aLight)
        {
        iTheme.iBg = TRgb(0x06, 0x0D, 0x21);
        iTheme.iPanel = TRgb(0x0C, 0x16, 0x2D);
        iTheme.iRaised = TRgb(0x13, 0x20, 0x3D);
        iTheme.iLine = TRgb(0x2A, 0x3A, 0x5E);
        iTheme.iText = TRgb(0xD3, 0xDC, 0xEF);
        iTheme.iStrong = TRgb(0xFF, 0xFF, 0xFF);
        iTheme.iDim = TRgb(0x94, 0xA7, 0xCC);
        iTheme.iFaint = TRgb(0x75, 0x86, 0xAA);
        iTheme.iAccent = TRgb(0x20, 0xFF, 0xA7);
        iTheme.iAccentBg = TRgb(0x0B, 0x3A, 0x2C);
        iTheme.iMention = TRgb(0x5F, 0xE0, 0xB3);
        iTheme.iMentionBg = TRgb(0x12, 0x30, 0x2A);
        iTheme.iSelBg = TRgb(0x1C, 0x2B, 0x4B);
        iTheme.iError = TRgb(0xFF, 0x7A, 0x7A);
        }
    else
        {
        iTheme.iBg = TRgb(0xFF, 0xFF, 0xFF);
        iTheme.iPanel = TRgb(0xEE, 0xF1, 0xF7);
        iTheme.iRaised = TRgb(0xE2, 0xE7, 0xF1);
        iTheme.iLine = TRgb(0xC5, 0xCD, 0xDE);
        iTheme.iText = TRgb(0x1C, 0x23, 0x33);
        iTheme.iStrong = TRgb(0x00, 0x00, 0x00);
        iTheme.iDim = TRgb(0x54, 0x62, 0x82);
        iTheme.iFaint = TRgb(0x78, 0x84, 0xA0);
        iTheme.iAccent = TRgb(0x0B, 0x7A, 0x55);
        iTheme.iAccentBg = TRgb(0xD6, 0xF2, 0xE7);
        iTheme.iMention = TRgb(0x0B, 0x7A, 0x55);
        iTheme.iMentionBg = TRgb(0xE2, 0xF6, 0xEE);
        iTheme.iSelBg = TRgb(0xD6, 0xE0, 0xF4);
        iTheme.iError = TRgb(0xBE, 0x1E, 0x1E);
        }
    TRAPD(err, MakeEmojiStripsL());
    (void)err;
    }

TRgb CPulinaView::NickColour(const TDesC8& aNick) const
    {
    TBuf8<PU_NICK + 1> z(aNick.Left(PU_NICK - 1));
    TInt r, g, b;
    pu_nick_rgb((const char*)z.PtrZ(), iTheme.iLight, &r, &g, &b);
    return TRgb(r, g, b);
    }

// ===========================================================================
// Modes, buttons, connecting
// ===========================================================================

void CPulinaView::UpdateCbaL()
    {
    CEikButtonGroupContainer* cba = CEikButtonGroupContainer::Current();
    if (!cba)
        return;
    // The .rss labels are ASCII only; the ones with umlauts are set here
    if (iMode == EModeWelcome)
        {
        cba->SetCommandL(0, EPulinaCmdJoin, _L("Liity"));
        cba->SetCommandL(1, EPulinaCmdNone, KNullDesC);
        cba->SetCommandL(2, EPulinaCmdNone, KNullDesC);
        }
    else if (iMode == EModeRules)
        {
        cba->SetCommandL(0, EPulinaCmdRulesDone, _L("Valmis"));
        cba->SetCommandL(1, EPulinaCmdNone, KNullDesC);
        cba->SetCommandL(2, EPulinaCmdNone, KNullDesC);
        }
    else
        {
        cba->SetCommandL(0, EPulinaCmdReply, _L("Vastaa"));
        cba->SetCommandL(1, EPulinaCmdReact, iMode == EModeReact ? _L("Peru") : _L("Reagoi"));
        cba->SetCommandL(2, EPulinaCmdPeople, iMode == EModePeople ? _L("Piilota") : _L("Ihmiset"));
        }
    cba->SetCommandL(3, EEikCmdExit, _L("Sulje"));
    cba->DrawNow();
    }

void CPulinaView::SetModeL(TViewMode aMode)
    {
    iMode = aMode;
    PositionEditor();
    TBool editing = aMode != EModeRules;
    iEditor->MakeVisible(editing);
    iEditor->SetFocus(editing);
    if (aMode == EModePeople)
        RefreshPeopleL();
    UpdateCbaL();
    DrawDeferred();
    }

// The bottom row: the open buffer's name, the edit line, and on the right what
// waits elsewhere (or the connection's state). The editor moves only when the
// widths change.
void CPulinaView::PositionEditor()
    {
    TRect ed = iEditRect;
    if (iMode == EModeWelcome)
        {
        // "Nimimerkkisi:" before a short edit field
        ed.iTl.iX += iFont->TextWidthInPixels(_L("Nimimerkkisi:")) + 8;
        ed.iBr.iX = Min(ed.iBr.iX, ed.iTl.iX + CEikonEnv::Static()->NormalFont()->TextWidthInPixels(_L("MMMMMMMMMMMM")));
        }
    else
        {
        TBuf<PU_NICK> name;
        name.Copy(TPtrC8((const TUint8*)iCore->bufs[iCore->active]->name));
        ed.iTl.iX += TextWidth(name) + 8;
        TBuf<KActivityMax> activity;
        ActivityText(activity);
        if (activity.Length())
            ed.iBr.iX -= Min(TextWidth(activity), iEditRect.Width() / 3) + 8;
        if (ed.Width() < iEditRect.Width() / 3)
            ed.iTl.iX = ed.iBr.iX - iEditRect.Width() / 3;
        }
    if (ed == iEditFrame)
        return;
    iEditFrame = ed;
    ed.Shrink(3, 3);
    iEditor->SetExtent(ed.iTl, ed.Size());
    DrawDeferred();
    }

// What waits in other buffers: "Highlightit (2)  otso 1" (highlights in brackets),
// or before signing on, the connection's state
void CPulinaView::ActivityText(TDes& aText) const
    {
    aText.Zero();
    if (!iCore->registered)
        {
        aText = iStatus.Left(aText.MaxLength());
        return;
        }
    for (TInt i = 0; i < iCore->nbufs; i++)
        {
        const pu_buf* b = iCore->bufs[i];
        if (i == iCore->active || (b->unread == 0 && b->hilites == 0))
            continue;
        TBuf<PU_NICK + 8> item;
        item.Copy(TPtrC8((const TUint8*)b->name));
        if (b->hilites > 0)
            item.AppendFormat(_L(" (%d)"), b->hilites);
        else
            item.AppendFormat(_L(" %d"), b->unread);
        if (aText.Length() + item.Length() + 2 > aText.MaxLength())
            break;
        if (aText.Length())
            aText.Append(_L("  "));
        aText.Append(item);
        }
    }

// The people of the open channel, or of #pulina from a private chat
void CPulinaView::RefreshPeopleL()
    {
    TInt b = iCore->bufs[iCore->active]->kind == PU_BUF_CHANNEL ? iCore->active : 0;
    TInt n = iCore->bufs[b]->nmembers;
    iPeople.Reset();
    if (n > 0)
        {
        TInt* order = (TInt*)User::AllocLC(n * sizeof(TInt));
        n = pu_members_sorted(iCore, b, (int*)order, n);
        for (TInt i = 0; i < n; i++)
            User::LeaveIfError(iPeople.Append(order[i]));
        CleanupStack::PopAndDestroy(order);
        }
    iPeopleBuf = b;
    if (iPeopleSel >= iPeople.Count())
        iPeopleSel = Max(0, iPeople.Count() - 1);
    if (iPeopleTop > iPeopleSel)
        iPeopleTop = iPeopleSel;
    DrawDeferred();
    }

void CPulinaView::Connect()
    {
    iCore->quitting = 0;
    iCore->now = Now();
    iHistory->Stop();                   // the access point may be asked for again
    pu_disconnected(iCore, NULL, 0);    // a reconnect drops a live link too
    TRAPD(err, iConn->StartL());
    if (err != KErrNone)
        {
        TBuf<40> why;
        ErrorText(why, err);
        iStatus.Format(_L("Ei yhteytt\xE4: %S"), &why);
        DrawDeferred();
        }
    }

// After every call into the core: switch, notify, lay out, draw
void CPulinaView::AfterCoreL()
    {
    if (iCore->open_request >= 0)
        {
        TInt b = iCore->open_request;
        iCore->open_request = -1;
        SwitchBufL(b);
        }
    if (iCore->ui_request == PU_UI_NAMES)
        {
        iCore->ui_request = PU_UI_NONE;
        SetModeL(EModePeople);
        }
    if (iCore->alert)
        {
        iCore->alert = 0;
        Notify();
        }
    TInt changed = iCore->changed;
    if ((changed & PU_CH_STATUS) && iCore->registered)
        {
        // A nick picked with /nick is the one to come back with
        TPtrC8 wanted((const TUint8*)iCore->wanted);
        if (wanted.Length() > 0 && wanted != iNick)
            {
            iNick = wanted.Left(PU_NICK - 1);
            TRAPD(err, SaveConfigL());
            (void)err;
            }
        }
    if ((iCore->dirty_bufs & (1UL << iCore->active)) || (changed & PU_CH_BUFS))
        {
        if (iScroll > 0)
            iNewBelow = ETrue;
        RelayoutL();
        }
    if (iMode == EModePeople && (changed & (PU_CH_MEMBERS | PU_CH_TOPIC)))
        RefreshPeopleL();
    iCore->changed = 0;
    iCore->dirty_bufs = 0;
    PositionEditor();       // the buffer's name and what waits elsewhere change widths
    if (changed)
        DrawDeferred();
    }

void CPulinaView::UpdateNow()
    {
    iCore->now = Now();
    }

// ===========================================================================
// Layout
// ===========================================================================

TInt CPulinaView::CountComponentControls() const
    {
    return 1;
    }

CCoeControl* CPulinaView::ComponentControl(TInt /*aIndex*/) const
    {
    return iEditor;
    }

void CPulinaView::SizeChanged()
    {
    // No bar on top: the chat starts at the top edge, the bottom row holds the rest.
    // The edit line keeps the system font, so the row is as tall as that.
    TRect r = Rect();
    TInt editH = Max(iLineH, CEikonEnv::Static()->NormalFont()->HeightInPixels() + 2) + 6;
    iEditRect = TRect(r.iTl.iX + 2, r.iBr.iY - editH, r.iBr.iX - 2, r.iBr.iY - 1);
    iChatRect = TRect(r.iTl.iX, r.iTl.iY + 1, r.iBr.iX, iEditRect.iTl.iY - 1);
    iPeopleRect = TRect(iChatRect.iBr.iX - KPeopleW, iChatRect.iTl.iY, iChatRect.iBr.iX, iChatRect.iBr.iY);
    iEditFrame = TRect();       // PositionEditor moves the editor again
    if (!iEditor || !iCore)
        return;
    TRAPD(err, SetModeL(iMode); RelayoutL(); LayoutRulesL());
    (void)err;
    }

TInt CPulinaView::VisibleLines() const
    {
    return Max(1, iChatRect.Height() / iLineH);
    }

TInt CPulinaView::CharWidth(TText aChar) const
    {
    if (PU_IS_EMOJI(aChar))
        {
        TInt e = aChar - PU_EMOJI;
        if (iEmojiStrip[0])
            return iEmojiSize + 1;
        return e < iEmojiTextW.Count() ? iEmojiTextW[e] : iEmojiTextW[0];
        }
    if (aChar < 256)
        return iCharW[aChar];
    return iFont->CharWidthInPixels(aChar);
    }

TInt CPulinaView::TextWidth(const TDesC& aText) const
    {
    TInt w = 0;
    for (TInt i = 0; i < aText.Length(); i++)
        w += CharWidth(aText[i]);
    return w;
    }

// How many characters of aText fit in aWidth; at a space when it can
TInt CPulinaView::FitChars(const TDesC& aText, TInt aWidth, TBool aBreakAtSpace) const
    {
    TInt w = 0, i;
    const TInt n = aText.Length();
    for (i = 0; i < n; i++)
        {
        w += CharWidth(aText[i]);
        if (w > aWidth)
            break;
        }
    if (i >= n)
        return n;
    if (aBreakAtSpace)
        for (TInt k = i; k > 0; k--)
            if (aText[k] == ' ')
                return k;
    return Max(i, 1);
    }

TPtrC CPulinaView::RowText(const TRowInfo& aRow) const
    {
    return iPool->Mid(aRow.iTextPos, aRow.iTextLen);
    }

TPtrC CPulinaView::QuoteText(const TRowInfo& aRow) const
    {
    return iPool->Mid(aRow.iQuotePos, aRow.iQuoteLen);
    }

TInt CPulinaView::AppendPoolL(const TText* aText, TInt aLen)
    {
    if (iPool->Length() + aLen > iPool->Des().MaxLength())
        iPool = iPool->ReAllocL(Max(iPool->Des().MaxLength() * 2, iPool->Length() + aLen + 256));
    TInt pos = iPool->Length();
    iPool->Des().Append(aText, aLen);
    return pos;
    }

TInt CPulinaView::WrapWidth(const TRowInfo& aRow) const
    {
    TInt right = iChatRect.iBr.iX - 4, left = iChatRect.iTl.iX + 2;
    if (aRow.iType == PU_ROW_LINE && PU_IS_CHAT(aRow.iKind))
        return right - (left + iTextX);
    return right - (left + iTimeW);
    }

TInt CPulinaView::ReactWidth(const TRowInfo& aRow) const
    {
    TInt w = 0;
    for (TInt i = 0; i < aRow.iNReact; i++)
        {
        w += CharWidth((TText)aRow.iReact[i].emoji) + 6;
        if (aRow.iReact[i].count > 1)
            {
            TBuf<4> n;
            n.Num((TInt)aRow.iReact[i].count);
            w += TextWidth(n) + 1;
            }
        }
    return w;
    }

// From scratch, newest first. When scrolled up, the line at the bottom of the
// screen stays where it is.
void CPulinaView::RelayoutL()
    {
    TUint32 anchor = 0;
    TInt anchorSub = 0;
    if (iScroll > 0 && iScroll < iDisp.Count())
        {
        const TDispLine& d = iDisp[iScroll];
        anchor = iRowInfo[d.iRow].iLineId;
        TInt k = iScroll;
        while (k > 0 && iDisp[k - 1].iRow == d.iRow)
            k--;
        anchorSub = iScroll - k;
        }
    const TInt b = iCore->active;
    TInt n = pu_rows(iCore, b, NULL, 0);
    if (n > iRowsCap)
        {
        User::Free(iRows);
        iRows = NULL;
        iRowsCap = 0;
        iRows = (pu_row*)User::AllocL((n + 64) * sizeof(pu_row));
        iRowsCap = n + 64;
        }
    iNRows = pu_rows(iCore, b, iRows, iRowsCap);
    iRowInfo.Reset();
    iDisp.Reset();
    iPool->Des().Zero();
    iNextRow = iNRows - 1;
    iScroll = 0;
    if (anchor)
        {
        TInt found = -1;
        while (iNextRow >= 0 && found < 0)
            {
            LayoutRowL(iNextRow--);
            const TRowInfo& last = iRowInfo[iRowInfo.Count() - 1];
            if (last.iLineId <= anchor)
                found = iRowInfo.Count() - 1;
            }
        if (found >= 0)
            {
            for (TInt k = 0; k < iDisp.Count(); k++)
                if (iDisp[k].iRow == found)
                    {
                    iScroll = k + anchorSub;
                    break;
                    }
            }
        }
    ExtendLayoutL(iScroll + VisibleLines() + 1);
    if (iScroll >= iDisp.Count())
        iScroll = Max(0, iDisp.Count() - 1);
    if (iScroll == 0)
        iNewBelow = EFalse;
    }

void CPulinaView::ExtendLayoutL(TInt aLines)
    {
    while (iDisp.Count() < aLines && iNextRow >= 0)
        LayoutRowL(iNextRow--);
    }

void CPulinaView::LayoutRowL(TInt aCoreRow)
    {
    const TInt b = iCore->active;
    const pu_row& row = iRows[aCoreRow];
    const pu_buf* buf = iCore->bufs[b];
    if (row.line < 0 || row.line >= buf->nlines)
        return;
    const pu_line* l = buf->lines[row.line];

    TRowInfo info;
    info.iType = row.type;
    info.iLineId = l->id;
    info.iKind = l->kind;
    info.iFlags = l->flags;
    info.iTs = l->ts;
    info.iCont = row.cont;
    info.iNick.Copy(TPtrC8((const TUint8*)l->nick));
    info.iQuotePos = info.iQuoteLen = 0;
    info.iIndent = 0;
    info.iNReact = 0;
    info.iReactW = 0;
    info.iReactInline = EFalse;

    // The text: the line itself, or what the core writes for days, events, topics.
    // The core's info_ch is free scratch between calls into it.
    TBool chat = row.type == PU_ROW_LINE && PU_IS_CHAT(l->kind);
    if (chat)
        {
        info.iTextPos = iPool->Length();
        if (buf->kind == PU_BUF_HILITES && l->where[0] && User::StringLength((const TUint8*)l->where) > 0 &&
            TPtrC8((const TUint8*)l->where) != _L8("#pulina"))
            {
            TBuf<PU_NICK + 4> where;
            where.Copy(TPtrC8((const TUint8*)l->where));
            where.Insert(0, _L("["));
            where.Append(_L("] "));
            AppendPoolL(where.Ptr(), where.Length());
            }
        AppendPoolL((const TText*)l->text, l->len);
        info.iTextLen = iPool->Length() - info.iTextPos;
        }
    else
        {
        TInt len = pu_row_text(iCore, b, &row, iCore->info_ch, PU_TEXT);
        info.iTextPos = AppendPoolL((const TText*)iCore->info_ch, len);
        info.iTextLen = len;
        }
    if (row.type == PU_ROW_LINE && row.quote >= 0 && row.quote < buf->nlines)
        {
        const pu_line* q = buf->lines[row.quote];
        TBuf<PU_NICK + 2> who;
        who.Copy(TPtrC8((const TUint8*)q->nick));
        who.Append(_L(": "));
        info.iQuotePos = AppendPoolL(who.Ptr(), who.Length());
        AppendPoolL((const TText*)q->text, Min(q->len, 200));
        info.iQuoteLen = iPool->Length() - info.iQuotePos;
        }
    if (chat)
        {
        info.iNReact = Min((TInt)l->nreact, PU_REACTS);
        for (TInt i = 0; i < info.iNReact; i++)
            info.iReact[i] = l->react[i];
        info.iReactW = ReactWidth(info);
        if (l->kind == PU_ACTION)
            {
            TBuf<PU_NICK> nick;
            nick.Copy(info.iNick);
            info.iIndent = TextWidth(nick) + CharWidth(' ');
            }
        else if (!row.cont)
            {
            // A nick wider than its column is drawn whole; the first line makes room
            TBuf<PU_NICK + 2> shown;
            NickLabel(info, shown);
            info.iIndent = Max(0, TextWidth(shown) - (iNickW - 2));
            }
        }
    User::LeaveIfError(iRowInfo.Append(info));
    const TInt ri = iRowInfo.Count() - 1;

    // Wrap, top to bottom, then add to iDisp bottom first (it is newest first)
    TRowInfo& ri0 = iRowInfo[ri];
    const TPtrC text = RowText(ri0);
    const TInt width = WrapWidth(ri0);
    TDispLine lines[32];        // a full 512-character line wraps to about ten
    TInt n = 0;
    if (ri0.iQuoteLen > 0)
        {
        lines[n].iRow = ri;
        lines[n].iStart = 0;
        lines[n].iLen = ri0.iQuoteLen;
        lines[n].iPart = EPartQuote;
        lines[n].iFirst = EFalse;
        lines[n].iLast = EFalse;
        n++;
        }
    TInt pos = 0;
    TBool first = ETrue;
    do
        {
        TInt w = width - (first ? ri0.iIndent : 0);
        TInt take = (row.type == PU_ROW_DAY || row.type == PU_ROW_UNREAD) ? text.Length() :
                    FitChars(text.Mid(pos), Max(w, 20), ETrue);
        lines[n].iRow = ri;
        lines[n].iStart = pos;
        lines[n].iLen = take;
        lines[n].iPart = EPartText;
        lines[n].iFirst = first;
        lines[n].iLast = EFalse;
        n++;
        pos += take;
        if (pos < text.Length() && text[pos] == ' ')
            pos++;
        first = EFalse;
        }
    while (pos < text.Length() && n < 30);
    lines[n - 1].iLast = ETrue;
    if (ri0.iNReact > 0)
        {
        const TDispLine& last = lines[n - 1];
        TInt used = TextWidth(text.Mid(last.iStart, last.iLen)) + (last.iFirst ? ri0.iIndent : 0);
        if (used + KGap + ri0.iReactW <= width)
            ri0.iReactInline = ETrue;
        else
            {
            lines[n].iRow = ri;
            lines[n].iStart = 0;
            lines[n].iLen = 0;
            lines[n].iPart = EPartReacts;
            lines[n].iFirst = EFalse;
            lines[n].iLast = EFalse;
            n++;
            }
        }
    for (TInt k = n - 1; k >= 0; k--)
        User::LeaveIfError(iDisp.Append(lines[k]));
    }

void CPulinaView::LayoutRulesL()
    {
    iRulesLines.Reset();
    if (!iRules)
        return;
    const TInt width = Rect().Width() - 16;
    const TDesC& all = *iRules;
    TInt start = 0, number = 0;
    while (start < all.Length())
        {
        TInt end = start;
        while (end < all.Length() && all[end] != '\n')
            end++;
        TInt stop = end;
        if (stop > start && all[stop - 1] == '\r')
            stop--;
        TInt style = ERulesBody, skip = 0, indent = KRulesIndent;
        if (stop - start >= 2 && all[start + 1] == ' ')
            {
            TText c = all[start];
            if (c == '#')
                style = ERulesHeading, skip = 2, indent = 0;
            else if (c == '-')
                style = ERulesTitle, skip = 2, number++;
            else if (c == '@')
                style = ERulesLink, skip = 2, indent = 0;
            }
        TInt pos = start + skip;
        TBool firstLine = ETrue;
        while (pos < stop)
            {
            TPtrC rest = all.Mid(pos, stop - pos);
            TInt take = FitChars(rest, width - indent, ETrue);
            TDispLine d;
            d.iRow = style;
            d.iStart = pos;
            d.iLen = take;
            d.iPart = style == ERulesTitle ? number : 0;
            d.iFirst = firstLine;
            d.iLast = EFalse;
            User::LeaveIfError(iRulesLines.Append(d));
            pos += take;
            if (pos < stop && all[pos] == ' ')
                pos++;
            firstLine = EFalse;
            }
        start = end + 1;
        }
    }

// ===========================================================================
// Drawing
// ===========================================================================

void CPulinaView::Draw(const TRect& /*aRect*/) const
    {
    CWindowGc& gc = SystemGc();
    gc.SetBrushStyle(CGraphicsContext::ESolidBrush);
    gc.SetBrushColor(iTheme.iBg);
    gc.SetPenStyle(CGraphicsContext::ENullPen);
    gc.DrawRect(Rect());
    gc.UseFont(iFont);
    if (iMode == EModeWelcome || iMode == EModeRules)
        DrawWelcome(gc);
    else
        {
        DrawStatusRow(gc);
        DrawChat(gc);
        if (iMode == EModePeople)
            DrawPeople(gc);
        if (iMode == EModeReact)
            DrawPalette(gc);
        }
    if (iMode != EModeRules)
        {
        gc.SetBrushStyle(CGraphicsContext::ENullBrush);
        gc.SetPenStyle(CGraphicsContext::ESolidPen);
        gc.SetPenColor(iTheme.iAccent);
        gc.DrawRect(iEditFrame);
        }
    gc.DiscardFont();
    }

// The bottom row around the edit line: the open buffer's name on the left, and on
// the right what waits elsewhere, highlights in the mention colour (or the state of
// the connection before signing on)
void CPulinaView::DrawStatusRow(CWindowGc& aGc) const
    {
    const TInt baseline = iEditRect.iTl.iY + (iEditRect.Height() - iLineH) / 2 + 1 + iAscent;
    aGc.SetBrushStyle(CGraphicsContext::ENullBrush);
    aGc.SetPenStyle(CGraphicsContext::ESolidPen);
    aGc.SetPenColor(iTheme.iLine);
    aGc.DrawLine(TPoint(iChatRect.iTl.iX, iEditRect.iTl.iY - 1), TPoint(iChatRect.iBr.iX, iEditRect.iTl.iY - 1));

    TBuf<PU_NICK> name;
    name.Copy(TPtrC8((const TUint8*)iCore->bufs[iCore->active]->name));
    aGc.SetPenColor(iTheme.iAccent);
    aGc.DrawText(name, TPoint(iEditRect.iTl.iX + 2, baseline));

    TInt x = iEditFrame.iBr.iX + 8;
    const TInt right = iEditRect.iBr.iX - 2;
    if (!iCore->registered)
        {
        TInt fit = FitChars(iStatus, right - x, EFalse);
        aGc.SetPenColor(iTheme.iDim);
        aGc.DrawText(iStatus.Left(fit), TPoint(x, baseline));
        return;
        }
    for (TInt i = 0; i < iCore->nbufs; i++)
        {
        const pu_buf* b = iCore->bufs[i];
        if (i == iCore->active || (b->unread == 0 && b->hilites == 0))
            continue;
        TBuf<PU_NICK + 8> item;
        item.Copy(TPtrC8((const TUint8*)b->name));
        if (b->hilites > 0)
            item.AppendFormat(_L(" (%d)"), b->hilites);
        else
            item.AppendFormat(_L(" %d"), b->unread);
        TInt w = TextWidth(item);
        if (x + w > right)
            break;
        aGc.SetPenColor(b->hilites > 0 ? iTheme.iMention : iTheme.iDim);
        aGc.DrawText(item, TPoint(x, baseline));
        x += w + TextWidth(_L("  "));
        }
    }

void CPulinaView::DrawChat(CWindowGc& aGc) const
    {
    const TInt vis = VisibleLines();
    TInt y = iChatRect.iBr.iY - iLineH;
    for (TInt k = 0; k < vis; k++)
        {
        TInt d = iScroll + k;
        if (d >= iDisp.Count())
            break;
        DrawDispLine(aGc, iDisp[d], y);
        y -= iLineH;
        }
    aGc.SetBrushStyle(CGraphicsContext::ENullBrush);
    aGc.SetPenStyle(CGraphicsContext::ESolidPen);
    if (iDisp.Count() == 0)
        {
        // pulina-app's own words for an empty channel
        TBuf<100> hint;
        const pu_buf* b = iCore->bufs[iCore->active];
        if (b->kind == PU_BUF_HILITES)
            hint = _L("Viestit, joissa mainitaan sinut, tulevat t\xE4h\xE4n.");
        else if (b->kind == PU_BUF_CHANNEL && b->joined)
            {
            TBuf<PU_NICK> name;
            name.Copy(TPtrC8((const TUint8*)b->name));
            hint.Format(_L("Olet kanavalla %S. Uudet viestit n\xE4kyv\xE4t t\xE4ss\xE4."), &name);
            }
        else
            hint = iStatus;
        aGc.SetPenColor(iTheme.iDim);
        aGc.DrawText(hint, TPoint(iChatRect.iTl.iX + 8, iChatRect.iTl.iY + 6 + iAscent));
        }
    if (iScroll > 0)
        {
        // more below: a small triangle, and a word when new lines came meanwhile
        TInt ax = iChatRect.iBr.iX - 14, ay = iChatRect.iBr.iY - 8;
        aGc.SetPenColor(iNewBelow ? iTheme.iAccent : iTheme.iDim);
        for (TInt k = 0; k < 4; k++)
            aGc.DrawLine(TPoint(ax + k, ay + k), TPoint(ax + 8 - k, ay + k));
        if (iNewBelow)
            {
            TPtrC word(_L("Uusia"));
            aGc.DrawText(word, TPoint(ax - 4 - TextWidth(word), ay + 4));
            }
        }
    }

void CPulinaView::DrawDispLine(CWindowGc& aGc, const TDispLine& aLine, TInt aY) const
    {
    const TRowInfo& row = iRowInfo[aLine.iRow];
    const TInt left = iChatRect.iTl.iX + 2, right = iChatRect.iBr.iX - 4;
    const TInt baseline = aY + 1 + iAscent;
    const TBool hilites = iCore->bufs[iCore->active]->kind == PU_BUF_HILITES;
    TEmojiBg ebg = EEmojiBgChat;
    TRect band(iChatRect.iTl.iX, aY, iChatRect.iBr.iX, aY + iLineH);

    if (row.iType == PU_ROW_LINE && row.iLineId == iSelId)
        {
        aGc.SetPenStyle(CGraphicsContext::ENullPen);
        aGc.SetBrushStyle(CGraphicsContext::ESolidBrush);
        aGc.SetBrushColor(iTheme.iSelBg);
        aGc.DrawRect(band);
        ebg = EEmojiBgSel;
        }
    else if (row.iType == PU_ROW_LINE && (row.iFlags & PU_F_HILITE) && !hilites)
        {
        aGc.SetPenStyle(CGraphicsContext::ENullPen);
        aGc.SetBrushStyle(CGraphicsContext::ESolidBrush);
        aGc.SetBrushColor(iTheme.iMentionBg);
        aGc.DrawRect(band);
        aGc.SetBrushColor(iTheme.iMention);
        aGc.DrawRect(TRect(band.iTl.iX, band.iTl.iY, band.iTl.iX + 2, band.iBr.iY));
        ebg = EEmojiBgMention;
        }
    aGc.SetBrushStyle(CGraphicsContext::ENullBrush);
    aGc.SetPenStyle(CGraphicsContext::ESolidPen);

    const TPtrC all = RowText(row);
    switch (row.iType)
        {
    case PU_ROW_DAY:
    case PU_ROW_UNREAD:
        {
        // ---- T\xE4n\xE4\xE4n ----, and "Uudet" in the accent colour
        TBool unread = row.iType == PU_ROW_UNREAD;
        TInt w = TextWidth(all);
        TInt mid = (left + right) / 2;
        TInt ly = aY + iLineH / 2;
        aGc.SetPenColor(unread ? iTheme.iAccent : iTheme.iLine);
        aGc.DrawLine(TPoint(left + 4, ly), TPoint(mid - w / 2 - 6, ly));
        aGc.DrawLine(TPoint(mid + w / 2 + 6, ly), TPoint(right, ly));
        aGc.SetPenColor(unread ? iTheme.iAccent : iTheme.iDim);
        aGc.DrawText(all, TPoint(mid - w / 2, baseline));
        return;
        }
    case PU_ROW_EVENTS:
        if (aLine.iFirst)
            {
            pu_ch clock[5];
            pu_clock(row.iTs, clock);
            aGc.SetPenColor(iTheme.iFaint);
            aGc.DrawText(TPtrC((const TText*)clock, 5), TPoint(left, baseline));
            }
        DrawRich(aGc, all.Mid(aLine.iStart, aLine.iLen), left + iTimeW, baseline, iTheme.iFaint, ebg);
        return;
    default:
        break;
        }

    if (!PU_IS_CHAT(row.iKind))
        {
        // Info, errors, topic changes: dim, from the nick column on
        if (aLine.iFirst)
            {
            pu_ch clock[5];
            pu_clock(row.iTs, clock);
            aGc.SetPenColor(iTheme.iFaint);
            aGc.DrawText(TPtrC((const TText*)clock, 5), TPoint(left, baseline));
            }
        DrawRich(aGc, all.Mid(aLine.iStart, aLine.iLen), left + iTimeW, baseline,
                 row.iKind == PU_ERROR ? iTheme.iError : iTheme.iDim, ebg);
        return;
        }

    const TInt textX = left + iTextX;
    if (aLine.iPart == EPartQuote)
        {
        // The line answered, one line, dim, with a small elbow pointing down at the reply
        TInt ex = textX - 8, ey = aY + iLineH / 2;
        aGc.SetPenColor(iTheme.iLine);
        aGc.DrawLine(TPoint(ex, aY + iLineH), TPoint(ex, ey));
        aGc.DrawLine(TPoint(ex, ey), TPoint(textX - 2, ey));
        TPtrC quote = QuoteText(row);
        TInt fit = FitChars(quote, right - textX, EFalse);
        DrawRich(aGc, quote.Left(fit), textX, baseline, iTheme.iFaint, ebg);
        return;
        }
    if (aLine.iPart == EPartReacts)
        {
        DrawReacts(aGc, row, textX, aY, ebg);
        return;
        }

    TBuf<PU_NICK + 2> nick;
    nick.Copy(row.iNick);
    if (aLine.iFirst && !row.iCont)
        {
        pu_ch clock[5];
        pu_clock(row.iTs, clock);
        aGc.SetPenColor(iTheme.iFaint);
        aGc.DrawText(TPtrC((const TText*)clock, 5), TPoint(left, baseline));
        TBuf<PU_NICK + 2> shown;
        NickLabel(row, shown);
        TInt w = TextWidth(shown);
        // Right-aligned in its column; a longer one starts at the column and runs on
        TInt nx = w > iNickW - 2 ? left + iTimeW : left + iTimeW + iNickW - w;
        aGc.SetPenColor(row.iKind == PU_NOTICE ? iTheme.iDim : NickColour(row.iNick));
        aGc.DrawText(shown, TPoint(nx, baseline));
        }
    TInt x = textX;
    if (aLine.iFirst && row.iKind == PU_ACTION)
        {
        aGc.SetPenColor(NickColour(row.iNick));
        aGc.DrawText(nick, TPoint(x, baseline));
        x += row.iIndent;
        }
    else if (aLine.iFirst)
        x += row.iIndent;       // room for a long nick
    x = DrawRich(aGc, all.Mid(aLine.iStart, aLine.iLen), x, baseline,
                 (row.iFlags & PU_F_OWN) ? iTheme.iStrong : row.iKind == PU_NOTICE ? iTheme.iDim : iTheme.iText, ebg);
    if (aLine.iLast && row.iReactInline)
        DrawReacts(aGc, row, x + KGap, aY, ebg);
    }

// What the nick column shows: "nick", "-nick-" for a notice, "*" for /me
void CPulinaView::NickLabel(const TRowInfo& aRow, TDes& aOut) const
    {
    TBuf<PU_NICK> nick;
    nick.Copy(aRow.iNick);
    if (aRow.iKind == PU_ACTION)
        aOut = _L("*");
    else if (aRow.iKind == PU_NOTICE)
        {
        aOut = _L("-");
        aOut.Append(nick);
        aOut.Append('-');
        }
    else
        aOut = nick;
    }

void CPulinaView::DrawReacts(CWindowGc& aGc, const TRowInfo& aRow, TInt aX, TInt aY, TEmojiBg aBg) const
    {
    const TInt baseline = aY + 1 + iAscent;
    TInt x = aX;
    for (TInt i = 0; i < aRow.iNReact; i++)
        {
        const pu_react& r = aRow.iReact[i];
        TBuf<4> count;
        if (r.count > 1)
            count.Num((TInt)r.count);
        TInt w = CharWidth((TText)r.emoji) + (count.Length() ? TextWidth(count) + 1 : 0) + 4;
        aGc.SetPenColor(r.mine ? iTheme.iAccent : iTheme.iLine);
        aGc.DrawRoundRect(TRect(x, aY + 1, x + w, aY + iLineH - 1), TSize(3, 3));
        DrawEmoji(aGc, r.emoji - PU_EMOJI, x + 2, baseline, aBg);
        if (count.Length())
            {
            aGc.SetPenColor(r.mine ? iTheme.iAccent : iTheme.iDim);
            aGc.DrawText(count, TPoint(x + 3 + CharWidth((TText)r.emoji), baseline));
            }
        x += w + 2;
        }
    }

// Text with emoji pictures in it; returns where it ended
TInt CPulinaView::DrawRich(CWindowGc& aGc, const TDesC& aText, TInt aX, TInt aBaseline, TRgb aColour,
                           TEmojiBg aBg) const
    {
    TInt start = 0;
    const TInt n = aText.Length();
    for (TInt i = 0; i <= n; i++)
        {
        if (i < n && !PU_IS_EMOJI(aText[i]))
            continue;
        if (i > start)
            {
            TPtrC run = aText.Mid(start, i - start);
            aGc.SetPenColor(aColour);   // an emoji without a picture drew in another colour
            aGc.DrawText(run, TPoint(aX, aBaseline));
            aX += TextWidth(run);
            }
        if (i < n)
            {
            DrawEmoji(aGc, aText[i] - PU_EMOJI, aX, aBaseline, aBg);
            aX += CharWidth(aText[i]);
            }
        start = i + 1;
        }
    return aX;
    }

void CPulinaView::DrawEmoji(CWindowGc& aGc, TInt aIndex, TInt aX, TInt aBaseline, TEmojiBg aBg) const
    {
    if (aIndex < 0 || aIndex >= pu_emoji_count())
        aIndex = 0;
    if (iEmojiStrip[aBg] && aIndex < iEmojiCount)
        {
        TInt top = aBaseline - iAscent - 1 + (iLineH - iEmojiSize) / 2;
        aGc.BitBlt(TPoint(aX, top), iEmojiStrip[aBg], TRect(TPoint(aIndex * iEmojiSize, 0), TSize(iEmojiSize, iEmojiSize)));
        return;
        }
    // No pictures: the short text from emoji_tab.h, faint, in the pen colour's place
    TBuf<16> text;
    text.Copy(TPtrC8((const TUint8*)pu_emoji_fallback(aIndex)));
    aGc.SetPenColor(iTheme.iFaint);
    aGc.DrawText(text, TPoint(aX + 1, aBaseline));
    }

// Where the list of people starts in its pane: under the topic's lines and the title
TInt CPulinaView::PeopleListTop() const
    {
    TInt y = iPeopleRect.iTl.iY + 2;
    const pu_buf* b = iCore->bufs[iPeopleBuf];
    if (b->topic_len > 0)
        {
        TPtrC topic((const TText*)b->topic, b->topic_len);
        const TInt width = iPeopleRect.Width() - 10;
        TInt pos = 0;
        for (TInt k = 0; k < KTopicLines && pos < topic.Length(); k++, y += iLineH)
            {
            pos += FitChars(topic.Mid(pos), width, ETrue);
            if (pos < topic.Length() && topic[pos] == ' ')
                pos++;
            }
        y += 3;
        }
    return y + iLineH + 2;
    }

void CPulinaView::DrawPeople(CWindowGc& aGc) const
    {
    aGc.SetPenStyle(CGraphicsContext::ENullPen);
    aGc.SetBrushStyle(CGraphicsContext::ESolidBrush);
    aGc.SetBrushColor(iTheme.iPanel);
    aGc.DrawRect(iPeopleRect);
    aGc.SetBrushColor(iTheme.iLine);
    aGc.DrawRect(TRect(iPeopleRect.iTl.iX, iPeopleRect.iTl.iY, iPeopleRect.iTl.iX + 1, iPeopleRect.iBr.iY));
    aGc.SetBrushStyle(CGraphicsContext::ENullBrush);
    aGc.SetPenStyle(CGraphicsContext::ESolidPen);

    const pu_buf* b = iCore->bufs[iPeopleBuf];
    TInt x = iPeopleRect.iTl.iX + 6, y = iPeopleRect.iTl.iY + 2;
    const TInt width = iPeopleRect.iBr.iX - x - 4;

    // The topic (it had the top bar before), a few lines of it
    if (b->topic_len > 0)
        {
        TPtrC topic((const TText*)b->topic, b->topic_len);
        TInt pos = 0;
        for (TInt k = 0; k < KTopicLines && pos < topic.Length(); k++, y += iLineH)
            {
            TPtrC rest = topic.Mid(pos);
            TInt take = FitChars(rest, width, ETrue);
            DrawRich(aGc, rest.Left(take), x, y + 1 + iAscent, iTheme.iDim, EEmojiBgChat);
            pos += take;
            if (pos < topic.Length() && topic[pos] == ' ')
                pos++;
            }
        aGc.SetPenColor(iTheme.iLine);
        aGc.DrawLine(TPoint(iPeopleRect.iTl.iX + 1, y + 1), TPoint(iPeopleRect.iBr.iX, y + 1));
        y += 3;
        }
    TBuf<40> title;
    title.Format(_L("Ihmiset (%d)"), iPeople.Count());
    aGc.SetPenColor(iTheme.iStrong);
    aGc.DrawText(title, TPoint(x, y + iAscent));
    y += iLineH + 2;
    y = Max(y, PeopleListTop());
    const TInt rows = (iPeopleRect.iBr.iY - y) / iLineH;
    for (TInt i = iPeopleTop; i < iPeople.Count() && i < iPeopleTop + rows; i++, y += iLineH)
        {
        TInt m = iPeople[i];
        if (m < 0 || m >= b->nmembers)
            continue;
        const pu_member& member = b->members[m];
        if (i == iPeopleSel)
            {
            aGc.SetPenStyle(CGraphicsContext::ENullPen);
            aGc.SetBrushStyle(CGraphicsContext::ESolidBrush);
            aGc.SetBrushColor(iTheme.iSelBg);
            aGc.DrawRect(TRect(iPeopleRect.iTl.iX + 1, y, iPeopleRect.iBr.iX, y + iLineH));
            aGc.SetBrushStyle(CGraphicsContext::ENullBrush);
            aGc.SetPenStyle(CGraphicsContext::ESolidPen);
            }
        TPtrC8 nick8((const TUint8*)member.nick);
        TBuf<PU_NICK + 1> nick;
        if (member.mode)
            nick.Append((TChar)member.mode);
        TBuf<PU_NICK> plain;
        plain.Copy(nick8);
        nick.Append(plain);
        aGc.SetPenColor(member.mode ? iTheme.iAccent : iTheme.iDim);
        aGc.DrawText(nick.Left(member.mode ? 1 : 0), TPoint(x, y + 1 + iAscent));
        aGc.SetPenColor(NickColour(nick8));
        TInt fit = FitChars(plain, iPeopleRect.iBr.iX - x - 14, EFalse);
        aGc.DrawText(plain.Left(fit), TPoint(x + 10, y + 1 + iAscent));
        }
    }

void CPulinaView::DrawPalette(CWindowGc& aGc) const
    {
    TInt b = iReactBuf, li = pu_find_line(iCore, b, iReactId);
    TBuf<PU_NICK + 12> title(_L("Reagoi"));
    if (li >= 0)
        {
        TBuf<PU_NICK> nick;
        nick.Copy(TPtrC8((const TUint8*)iCore->bufs[b]->lines[li]->nick));
        title.Append(_L(": "));
        title.Append(nick);
        }
    const TInt cellW = Max(CharWidth(PU_EMOJI + 1), iEmojiSize) + iFont->TextWidthInPixels(_L("0")) + 10;
    const TInt titleW = TextWidth(title) + 12;
    TInt w = titleW + KPalette * cellW + 8;
    TRect box(iEditRect.iTl.iX, iChatRect.iBr.iY - iLineH - 8, Min(iEditRect.iTl.iX + w, iChatRect.iBr.iX - 2),
              iChatRect.iBr.iY);
    aGc.SetPenStyle(CGraphicsContext::ESolidPen);
    aGc.SetPenColor(iTheme.iAccent);
    aGc.SetBrushStyle(CGraphicsContext::ESolidBrush);
    aGc.SetBrushColor(iTheme.iRaised);
    aGc.DrawRect(box);
    aGc.SetBrushStyle(CGraphicsContext::ENullBrush);
    const TInt baseline = box.iTl.iY + 4 + iAscent;
    aGc.SetPenColor(iTheme.iStrong);
    aGc.DrawText(title, TPoint(box.iTl.iX + 6, baseline));
    TInt x = box.iTl.iX + titleW;
    for (TInt i = 0; i < KPalette; i++, x += cellW)
        {
        if (i == iPaletteSel)
            {
            aGc.SetPenColor(iTheme.iAccent);
            aGc.DrawRoundRect(TRect(x, box.iTl.iY + 2, x + cellW - 2, box.iBr.iY - 2), TSize(3, 3));
            }
        TBuf<2> digit;
        digit.Num((i + 1) % 10);
        aGc.SetPenColor(iTheme.iFaint);
        aGc.DrawText(digit, TPoint(x + 3, baseline));
        DrawEmoji(aGc, i + 1, x + 4 + iFont->TextWidthInPixels(digit), baseline, EEmojiBgRaised);
        }
    }

void CPulinaView::DrawWelcome(CWindowGc& aGc) const
    {
    TRect r = Rect();
    TInt x = r.iTl.iX + 8, y = r.iTl.iY + 4;
    aGc.SetBrushStyle(CGraphicsContext::ENullBrush);
    aGc.SetPenStyle(CGraphicsContext::ESolidPen);
    aGc.SetPenColor(iTheme.iAccent);
    TPtrC title(iMode == EModeWelcome ? _L("Tervetuloa Pulinaan") : _L("Pulinan s\xE4\xE4nn\xF6t"));
    aGc.DrawText(title, TPoint(x, y + iAscent));
    aGc.SetPenColor(iTheme.iDim);
    TPtrC where(_L("#pulina @ QuakeNet"));
    aGc.DrawText(where, TPoint(r.iBr.iX - 8 - TextWidth(where), y + iAscent));
    y += iLineH + 2;
    aGc.SetPenColor(iTheme.iLine);
    aGc.DrawLine(TPoint(x, y), TPoint(r.iBr.iX - 8, y));
    y += 3;

    // The rules, scrolled with the arrows
    const TInt bottom = iMode == EModeWelcome ? iEditRect.iTl.iY - 4 : r.iBr.iY - 2;
    const TInt rows = (bottom - y) / iLineH;
    for (TInt i = iRulesTop; i < iRulesLines.Count() && i < iRulesTop + rows; i++, y += iLineH)
        {
        const TDispLine& d = iRulesLines[i];
        TPtrC text = iRules->Mid(d.iStart, d.iLen);
        TInt tx = x + (d.iRow == ERulesBody || d.iRow == ERulesTitle ? KRulesIndent : 0);
        const TInt baseline = y + 1 + iAscent;
        switch (d.iRow)
            {
        case ERulesHeading:
            aGc.SetPenColor(iTheme.iStrong);
            break;
        case ERulesTitle:
            if (d.iFirst)
                {
                TBuf<6> num;
                num.Format(_L("%d."), d.iPart);
                aGc.SetPenColor(iTheme.iAccent);
                aGc.DrawText(num, TPoint(x, baseline));
                }
            aGc.SetPenColor(iTheme.iText);
            break;
        case ERulesLink:
            aGc.SetPenColor(iTheme.iAccent);
            break;
        default:
            aGc.SetPenColor(iTheme.iDim);
            break;
            }
        aGc.DrawText(text, TPoint(tx, baseline));
        }
    if (iRulesTop + rows < iRulesLines.Count())
        {
        TInt ax = r.iBr.iX - 14, ay = bottom - 6;
        aGc.SetPenColor(iTheme.iAccent);
        for (TInt k = 0; k < 4; k++)
            aGc.DrawLine(TPoint(ax + k, ay + k), TPoint(ax + 8 - k, ay + k));
        }
    if (iMode == EModeWelcome)
        {
        const TInt baseline = iEditRect.iTl.iY + 4 + iAscent;
        aGc.SetPenColor(iTheme.iText);
        aGc.DrawText(_L("Nimimerkkisi:"), TPoint(iEditRect.iTl.iX + 2, baseline));
        aGc.SetPenColor(iTheme.iDim);
        TPtrC hint(_L("Enter: hyv\xE4ksyt s\xE4\xE4nn\xF6t ja liityt"));
        TInt hx = iEditFrame.iBr.iX + 8;
        if (hx + TextWidth(hint) <= r.iBr.iX - 4)
            aGc.DrawText(hint, TPoint(hx, baseline));
        }
    }

// ===========================================================================
// Keys
// ===========================================================================

TCoeInputCapabilities CPulinaView::InputCapabilities() const
    {
    // Lets the FEP (the Chr key's character table etc.) talk to the edit line
    if (iMode != EModeRules)
        return iEditor->InputCapabilities();
    return TCoeInputCapabilities(TCoeInputCapabilities::ENone);
    }

TKeyResponse CPulinaView::OfferKeyEventL(const TKeyEvent& aKeyEvent, TEventCode aType)
    {
    if (aType != EEventKey)
        return EKeyWasNotConsumed;
    const TUint code = aKeyEvent.iCode;
    const TInt rulesRows = Max(1, (Rect().Height() - 2 * iLineH) / iLineH);
    switch (iMode)
        {
    case EModeWelcome:
    case EModeRules:
        if (code == EKeyUpArrow || code == EKeyDownArrow)
            {
            TInt step = code == EKeyUpArrow ? -1 : 1;
            if (aKeyEvent.iModifiers & (EModifierShift | EModifierCtrl))
                step *= rulesRows;
            iRulesTop = Max(0, Min(iRulesTop + step, iRulesLines.Count() - rulesRows));
            DrawDeferred();
            return EKeyWasConsumed;
            }
        if (iMode == EModeRules)
            {
            if (code == EKeyEnter || code == EKeyEscape)
                SetModeL(EModeChat);
            return EKeyWasConsumed;
            }
        if (code == EKeyEnter)
            {
            JoinFromWelcomeL();
            return EKeyWasConsumed;
            }
        return iEditor->OfferKeyEventL(aKeyEvent, aType);

    case EModePeople:
        {
        const TInt rows = Max(1, (iPeopleRect.iBr.iY - PeopleListTop()) / iLineH);
        if (code == EKeyUpArrow || code == EKeyDownArrow)
            {
            iPeopleSel += code == EKeyUpArrow ? -1 : 1;
            iPeopleSel = Max(0, Min(iPeopleSel, iPeople.Count() - 1));
            if (iPeopleSel < iPeopleTop)
                iPeopleTop = iPeopleSel;
            if (iPeopleSel >= iPeopleTop + rows)
                iPeopleTop = iPeopleSel - rows + 1;
            DrawDeferred();
            return EKeyWasConsumed;
            }
        if (code == EKeyEscape)
            {
            SetModeL(EModeChat);
            return EKeyWasConsumed;
            }
        if (code == EKeyEnter && iEditor->TextLength() == 0 && iPeopleSel < iPeople.Count())
            {
            // A private chat with the one picked
            const pu_buf* b = iCore->bufs[iPeopleBuf];
            TInt m = iPeople[iPeopleSel];
            if (m >= 0 && m < b->nmembers)
                {
                TInt q = pu_open_query(iCore, b->members[m].nick);
                SetModeL(EModeChat);
                if (q >= 0)
                    SwitchBufL(q);
                AfterCoreL();
                }
            return EKeyWasConsumed;
            }
        return ChatKeyL(aKeyEvent);
        }

    case EModeReact:
        if (code == EKeyLeftArrow || code == EKeyRightArrow)
            {
            iPaletteSel = (iPaletteSel + (code == EKeyLeftArrow ? KPalette - 1 : 1)) % KPalette;
            DrawDeferred();
            return EKeyWasConsumed;
            }
        if (code >= '0' && code <= '9')
            {
            ReactL(code == '0' ? 9 : code - '1');
            return EKeyWasConsumed;
            }
        if (code == EKeyEnter)
            {
            ReactL(iPaletteSel);
            return EKeyWasConsumed;
            }
        if (code == EKeyEscape)
            SetModeL(EModeChat);
        return EKeyWasConsumed;

    default:
        return ChatKeyL(aKeyEvent);
        }
    }

TKeyResponse CPulinaView::ChatKeyL(const TKeyEvent& aKeyEvent)
    {
    const TUint code = aKeyEvent.iCode;
    const TBool ctrl = (aKeyEvent.iModifiers & EModifierCtrl) != 0;
    const TBool shift = (aKeyEvent.iModifiers & EModifierShift) != 0;
    if (code != EKeyTab)
        iCompleting = EFalse;
    switch (code)
        {
    case EKeyEnter:
        SendCurrentL();
        return EKeyWasConsumed;
    case EKeyUpArrow:
        if (ctrl || shift)
            ScrollL(VisibleLines() - 1);
        else
            SelectL(1);
        return EKeyWasConsumed;
    case EKeyDownArrow:
        if (ctrl || shift)
            ScrollL(-(VisibleLines() - 1));
        else
            SelectL(-1);
        return EKeyWasConsumed;
    case EKeyEscape:
        ClearSelection();
        return EKeyWasConsumed;
    case EKeyTab:
        CompleteNickL();
        return EKeyWasConsumed;
    case EKeyLeftArrow:
    case EKeyRightArrow:
        if (ctrl || iEditor->TextLength() == 0)
            {
            TInt n = iCore->nbufs;
            SwitchBufL((iCore->active + (code == EKeyLeftArrow ? n - 1 : 1)) % n);
            return EKeyWasConsumed;
            }
        break;
    default:
        break;
        }
    if (ctrl && aKeyEvent.iScanCode >= '1' && aKeyEvent.iScanCode <= '9')
        {
        SwitchBufL(aKeyEvent.iScanCode - '1');     // Pulina's numbered channels
        return EKeyWasConsumed;
        }
    return iEditor->OfferKeyEventL(aKeyEvent, EEventKey);
    }

void CPulinaView::ShowError(TInt aCode)
    {
    switch (aCode)
        {
    case PU_ERR_OFFLINE:
        CEikonEnv::Static()->InfoMsg(_L("Ei yhteytt\xE4"));
        break;
    case PU_ERR_NOTARGET:
        CEikonEnv::Static()->InfoMsg(_L("T\xE4\xE4lt\xE4 ei voi l\xE4hett\xE4\xE4"));
        break;
    case PU_ERR_USAGE:
        CEikonEnv::Static()->InfoMsg(_L("Komento tarvitsee lis\xE4\xE4 tietoja"));
        break;
    default:
        break;
        }
    }

void CPulinaView::SendCurrentL()
    {
    TInt len = iEditor->TextLength();
    if (len == 0)
        return;
    HBufC* text = HBufC::NewLC(len);
    TPtr t = text->Des();
    iEditor->GetText(t);
    if (iCore->bufs[iCore->active]->kind == PU_BUF_HILITES)
        SwitchBufL(0);      // Highlightit is a list: talk on #pulina
    UpdateNow();
    TInt r = pu_say(iCore, iCore->active, (const pu_ch*)t.Ptr(), t.Length());
    CleanupStack::PopAndDestroy(text);
    if (r == PU_OK || r == PU_QUITTING)
        {
        iEditor->SetTextL(&KNullDesC());
        iEditor->DrawNow();
        iSelId = 0;
        iScroll = 0;
        }
    else
        ShowError(r);
    AfterCoreL();
    if (r == PU_OK)
        {
        RelayoutL();
        DrawDeferred();
        }
    }

TInt CPulinaView::FindRowInfo(TUint32 aLineId) const
    {
    for (TInt i = 0; i < iRowInfo.Count(); i++)
        if (iRowInfo[i].iType == PU_ROW_LINE && iRowInfo[i].iLineId == aLineId)
            return i;
    return KErrNotFound;
    }

// Up picks the line above (1), down the one below (-1); past the newest the
// selection goes and the chat follows the newest lines again
void CPulinaView::SelectL(TInt aDirection)
    {
    TInt r = iSelId ? FindRowInfo(iSelId) : -1;
    for (;;)
        {
        TInt next = r + aDirection;
        if (next < 0)
            {
            ClearSelection();
            return;
            }
        while (next >= iRowInfo.Count() && iNextRow >= 0)
            LayoutRowL(iNextRow--);
        if (next >= iRowInfo.Count())
            {
            DrawDeferred();     // at the oldest line kept
            return;
            }
        r = next;
        if (iRowInfo[r].iType == PU_ROW_LINE && PU_IS_CHAT(iRowInfo[r].iKind))
            break;
        }
    iSelId = iRowInfo[r].iLineId;
    TInt firstDisp = -1, lastDisp = -1;
    for (TInt k = 0; k < iDisp.Count(); k++)
        if (iDisp[k].iRow == r)
            {
            if (firstDisp < 0)
                firstDisp = k;
            lastDisp = k;
            }
    const TInt vis = VisibleLines();
    if (lastDisp >= iScroll + vis)
        iScroll = lastDisp - vis + 1;
    if (firstDisp >= 0 && firstDisp < iScroll)
        iScroll = firstDisp;
    ExtendLayoutL(iScroll + vis + 1);
    DrawDeferred();
    }

void CPulinaView::ClearSelection()
    {
    TBool wasUp = iScroll > 0;
    iSelId = 0;
    iScroll = 0;
    iNewBelow = EFalse;
    if (wasUp)
        {
        TRAPD(err, RelayoutL());
        (void)err;
        }
    DrawDeferred();
    }

void CPulinaView::ScrollL(TInt aLines)
    {
    const TInt vis = VisibleLines();
    iScroll += aLines;
    ExtendLayoutL(iScroll + vis + 1);
    TInt maxScroll = Max(0, iDisp.Count() - vis);
    if (iScroll > maxScroll)
        iScroll = maxScroll;
    if (iScroll <= 0)
        {
        iScroll = 0;
        if (iNewBelow)
            RelayoutL();
        iNewBelow = EFalse;
        }
    DrawDeferred();
    }

void CPulinaView::SwitchBufL(TInt aIndex)
    {
    if (aIndex < 0 || aIndex >= iCore->nbufs)
        return;
    pu_set_active(iCore, aIndex);
    iScroll = 0;
    iSelId = 0;
    iNewBelow = EFalse;
    RelayoutL();
    iCore->dirty_bufs &= ~(1UL << iCore->active);
    if (iMode == EModePeople)
        RefreshPeopleL();
    PositionEditor();
    DrawDeferred();
    }

// The selected line, else the newest one someone else said
void CPulinaView::TargetLine(TInt& aBuf, TInt& aLine) const
    {
    aBuf = iCore->active;
    aLine = iSelId ? pu_find_line(iCore, aBuf, iSelId) : -1;
    if (aLine < 0)
        aLine = pu_last_other(iCore, aBuf);
    }

// "nick: " in front of the edit line, as Pulina sends replies
void CPulinaView::ReplyL()
    {
    TInt b, li;
    TargetLine(b, li);
    if (li < 0)
        {
        CEikonEnv::Static()->InfoMsg(_L("Ei viesti\xE4, johon vastata"));
        return;
        }
    const pu_line* l = iCore->bufs[b]->lines[li];
    TBuf<PU_NICK + 2> prefix;
    prefix.Copy(TPtrC8((const TUint8*)l->nick));
    prefix.Append(_L(": "));
    if (iCore->bufs[b]->kind == PU_BUF_HILITES)
        {
        TInt where = pu_find_buf(iCore, l->where);
        SwitchBufL(where >= 0 ? where : 0);
        }
    else
        pu_reply_hint(iCore, b, li);

    TInt len = iEditor->TextLength();
    HBufC* text = HBufC::NewLC(len + prefix.Length());
    TPtr t = text->Des();
    iEditor->GetText(t);
    char old[PU_NICK];
    if (pu_parse_address((const pu_ch*)t.Ptr(), t.Length(), old) > 0)
        {
        TInt colon = t.Locate(':');
        TInt end = colon + 1;
        while (end < t.Length() && t[end] == ' ')
            end++;
        t.Delete(0, end);
        }
    t.Insert(0, prefix);
    iEditor->SetTextL(&t);
    iEditor->SetCursorPosL(t.Length(), EFalse);
    CleanupStack::PopAndDestroy(text);
    ClearSelection();
    if (iMode != EModeChat)
        SetModeL(EModeChat);
    }

void CPulinaView::OpenPaletteL()
    {
    TInt b, li;
    TargetLine(b, li);
    if (li < 0)
        {
        CEikonEnv::Static()->InfoMsg(_L("Ei viesti\xE4, johon reagoida"));
        return;
        }
    iReactBuf = b;
    iReactId = iCore->bufs[b]->lines[li]->id;
    iPaletteSel = 0;
    SetModeL(EModeReact);
    }

void CPulinaView::ReactL(TInt aSlot)
    {
    TInt li = pu_find_line(iCore, iReactBuf, iReactId);
    SetModeL(EModeChat);
    if (li < 0)
        return;
    UpdateNow();
    TInt r = pu_react_to(iCore, iReactBuf, li, aSlot + 1);
    if (r != PU_OK)
        ShowError(r);
    ClearSelection();
    AfterCoreL();
    }

// Tab: the nick being typed, the ones who spoke lately first; Tab again for the next
void CPulinaView::CompleteNickL()
    {
    TInt len = iEditor->TextLength();
    HBufC* text = HBufC::NewLC(len + PU_NICK + 4);
    TPtr t = text->Des();
    iEditor->GetText(t);
    TInt cursor = Min(iEditor->CursorPos(), t.Length());
    if (!iCompleting)
        {
        TInt s = cursor;
        while (s > 0 && t[s - 1] != ' ')
            s--;
        if (s == cursor)
            {
            CleanupStack::PopAndDestroy(text);
            return;
            }
        iCompleteWord = t.Mid(s, Min(cursor - s, iCompleteWord.MaxLength()));
        iCompleteStart = s;
        iCompleteNth = 0;
        iCompleting = ETrue;
        }
    else
        iCompleteNth++;
    char out[PU_NICK];
    TInt n = pu_complete(iCore, iCore->active, (const pu_ch*)iCompleteWord.Ptr(), iCompleteWord.Length(),
                         iCompleteNth, out);
    if (n == 0)
        {
        iCompleting = EFalse;
        CleanupStack::PopAndDestroy(text);
        return;
        }
    TBuf<PU_NICK + 2> nick;
    nick.Copy(TPtrC8((const TUint8*)out));
    nick.Append(iCompleteStart == 0 ? _L(": ") : _L(" "));
    t.Replace(iCompleteStart, cursor - iCompleteStart, nick);
    iEditor->SetTextL(&t);
    iEditor->SetCursorPosL(iCompleteStart + nick.Length(), EFalse);
    CleanupStack::PopAndDestroy(text);
    }

void CPulinaView::JoinFromWelcomeL()
    {
    TBuf<40> typed;
    if (iEditor->TextLength() > typed.MaxLength())
        return;
    iEditor->GetText(typed);
    typed.Trim();
    TBuf8<PU_NICK> nick;
    TBool ascii = typed.Length() < PU_NICK;
    for (TInt i = 0; i < typed.Length() && ascii; i++)
        if (typed[i] < 0x21 || typed[i] > 0x7E)
            ascii = EFalse;
    if (ascii)
        nick.Copy(typed);
    if (!ascii || !pu_valid_nick((const char*)nick.PtrZ()))
        {
        CEikonEnv::Static()->InfoMsg(_L("Nimimerkki: A-Z, 0-9, - _ [ ] { } | ^ `, enint\xE4\xE4n 15"));
        return;
        }
    iNick = nick;
    iRulesAccepted = ETrue;
    TRAPD(err, SaveConfigL());
    if (err != KErrNone)
        CEikonEnv::Static()->InfoMsg(_L("pulina.ini ei tallentunut"));
    pu_set_nick(iCore, (const char*)iNick.PtrZ());
    iEditor->SetTextL(&KNullDesC());
    SetModeL(EModeChat);
    RelayoutL();
    Connect();
    }

// ===========================================================================
// Commands, menu, foreground
// ===========================================================================

void CPulinaView::HandleCommandL(TInt aCommand)
    {
    switch (aCommand)
        {
    case EPulinaCmdReply:
        ReplyL();
        break;
    case EPulinaCmdReact:
        if (iMode == EModeReact)
            SetModeL(EModeChat);
        else
            OpenPaletteL();
        break;
    case EPulinaCmdPeople:
        SetModeL(iMode == EModePeople ? EModeChat : EModePeople);
        break;
    case EPulinaCmdJoin:
        JoinFromWelcomeL();
        break;
    case EPulinaCmdRulesDone:
        SetModeL(EModeChat);
        break;
    case EPulinaCmdReconnect:
        if (iMode != EModeWelcome)
            Connect();
        break;
    case EPulinaCmdNick:
        if (iMode != EModeWelcome)
            {
            if (iMode != EModeChat)
                SetModeL(EModeChat);
            TPtrC cmd(KNickCmd);
            iEditor->SetTextL(&cmd);
            iEditor->SetCursorPosL(cmd.Length(), EFalse);
            DrawDeferred();
            }
        break;
    case EPulinaCmdCloseChat:
        if (iCore->active >= 2)
            {
            pu_close_buf(iCore, iCore->active);
            AfterCoreL();
            }
        else
            CEikonEnv::Static()->InfoMsg(_L("#pulina ja Highlightit pysyv\xE4t auki"));
        break;
    case EPulinaCmdRules:
        iRulesTop = 0;
        SetModeL(EModeRules);
        break;
    case EPulinaCmdTheme:
        SetTheme(!iTheme.iLight);
        {
        TRAPD(err, SaveConfigL());
        (void)err;
        }
        RelayoutL();
        DrawDeferred();
        break;
    case EPulinaCmdFontSmaller:
        ChangeFontL(-1);
        break;
    case EPulinaCmdFontBigger:
        ChangeFontL(1);
        break;
    case EPulinaCmdAbout:
        CEikonEnv::InfoWinL(_L("Pulina 9500 1.0 - Sami Vuori & Claude (Anthropic)"),
                            _L("pulina-app #pulinalle Nokia 9500:lla. Emojit: Twemoji, CC-BY 4.0"));
        break;
    default:
        break;
        }
    }

void CPulinaView::DynInitMenuPaneL(CEikMenuPane* aMenuPane)
    {
    aMenuPane->SetItemTextL(EPulinaCmdReconnect, _L("Yhdist\xE4 uudelleen"));
    aMenuPane->SetItemTextL(EPulinaCmdRules, _L("S\xE4\xE4nn\xF6t"));
    aMenuPane->SetItemTextL(EPulinaCmdTheme, iTheme.iLight ? _L("Tumma ulkoasu") : _L("Vaalea ulkoasu"));
    aMenuPane->SetItemDimmed(EPulinaCmdCloseChat, iCore->active < 2);
    aMenuPane->SetItemDimmed(EPulinaCmdReconnect, iMode == EModeWelcome);
    aMenuPane->SetItemDimmed(EPulinaCmdNick, iMode == EModeWelcome);
    aMenuPane->SetItemDimmed(EPulinaCmdFontSmaller, iFontChoice <= 0);
    aMenuPane->SetItemDimmed(EPulinaCmdFontBigger, iFontChoice >= iFontChoices.Count() - 1);
    }

void CPulinaView::SetForegroundL(TBool aForeground)
    {
    iForeground = aForeground;
    pu_set_foreground(iCore, aForeground);
    AfterCoreL();
    }

// Exit: say goodbye properly before the socket closes
void CPulinaView::QuitNow()
    {
    if (iCore && iCore->registered && iConn)
        iConn->SendNow(_L8("QUIT :Pulina (Nokia 9500)"));
    }

void CPulinaView::SendRaw(const char* aLine, TInt aLen)
    {
    TPtrC8 line((const TUint8*)aLine, aLen);
    TRAPD(err, iConn->SendL(line));     // never leave through the C core
    (void)err;
    }

void CPulinaView::Notify()
    {
    CEikonEnv::Beep();
    if (!iForeground)
        return;
    const pu_buf* b = iCore->bufs[iCore->alert_buf];
    if (b->nlines == 0)
        return;
    const pu_line* l = b->lines[b->nlines - 1];
    TBuf<100> info;
    info.Copy(TPtrC8((const TUint8*)l->nick));
    info.Append(_L(": "));
    for (TInt i = 0; i < l->len && info.Length() < info.MaxLength() - 12; i++)
        {
        TText c = (TText)l->text[i];
        if (PU_IS_EMOJI(c))
            {
            TBuf<16> fallback;
            fallback.Copy(TPtrC8((const TUint8*)pu_emoji_fallback(c - PU_EMOJI)));
            info.Append(fallback);
            }
        else
            info.Append(c);
        }
    CEikonEnv::Static()->InfoMsg(info);
    }

// ===========================================================================
// From the connection
// ===========================================================================

void CPulinaView::ConnStateL(TConnState aState, TInt aError)
    {
    UpdateNow();
    switch (aState)
        {
    case EConnIdle:
        if (iCore->quitting)
            iStatus = _L("Poistuit IRC:st\xE4");
        else if (aError != KErrNone)
            {
            TBuf<40> why;
            ErrorText(why, aError);
            iStatus.Format(_L("Ei yhteytt\xE4: %S"), &why);
            }
        else
            iStatus = _L("Ei yhteytt\xE4");
        pu_disconnected(iCore, NULL, 0);
        iHistory->Stop();       // the access point is gone
        break;
    case EConnStarting:
        iStatus = _L("Avataan yhteytt\xE4...");
        break;
    case EConnResolving:
    case EConnConnecting:
        iStatus = _L("Yhdistet\xE4\xE4n QuakeNetiin...");
        break;
    case EConnOnline:
        {
        iStatus = _L("Kirjaudutaan...");
        pu_connected(iCore);
        // #pulina's history alongside signing on, on the same access point
        TRAPD(err, StartHistoryL());
        if (err != KErrNone)
            HistoryFailedL(err, KNullDesC);
        break;
        }
    case EConnWaiting:
        {
        TBuf<40> why;
        ErrorText(why, aError);
        pu_disconnected(iCore, (const pu_ch*)why.Ptr(), why.Length());
        if (iCore->quitting)
            {
            iConn->Stop();      // /quit: stay off until the menu says otherwise
            return;
            }
        iStatus.Format(_L("Katkesi (%S), yritet\xE4\xE4n pian"), &why);
        break;
        }
        }
    AfterCoreL();
    DrawDeferred();
    }

// Local time minus UTC, rounded to the minute
static TInt UtcOffset()
    {
    TTime home, utc;
    home.HomeTime();
    utc.UniversalTime();
    TInt64 us = home.MicroSecondsFrom(utc).Int64();
    TInt mins = (us / TInt64(30000000)).GetTInt();     // half minutes
    mins = mins >= 0 ? (mins + 1) / 2 : (mins - 1) / 2;
    return mins * 60;
    }

// The first time the newest 300 lines; after a break, what came since the newest
// line here (backlog.rs asks the same way)
void CPulinaView::StartHistoryL()
    {
    if (iHistory->IsBusy())
        return;
    char after[24];
    TBuf8<80> path;
    if (pu_history_after(iCore, 0, UtcOffset(), after, sizeof(after)) > 0)
        {
        path.Copy(_L8("/backlog?limit=500&after="));
        path.Append(TPtrC8((const TUint8*)after));
        }
    else
        path.Copy(_L8("/backlog?limit=300"));

    // TLS needs randomness the phone has little of: the clocks, the system's random
    // numbers and the IRC traffic so far; BearSSL stretches it with HMAC_DRBG
    TBuf8<64> seed;
    TTime now;
    now.UniversalTime();
    TInt64 t = now.Int64();
    TUint32 words[12];
    words[0] = t.Low();
    words[1] = t.High();
    words[2] = User::TickCount();
    words[3] = iEntropy;
    words[4] = (TUint32)this;
    words[5] = (TUint32)&seed;
    for (TInt i = 6; i < 12; i++)
        words[i] = Math::Random() ^ (User::TickCount() << i);
    seed.Copy((const TUint8*)words, sizeof(words));

    // PulinaTls.exe joins the access point the IRC link uses, without asking again
    TUint32 iap = 0;
    if (iConn->Connection().GetIntSetting(_L("IAP\\Id"), iap) != KErrNone)
        iap = 0;
    TRAPD(err, iHistory->StartL(iap, path, seed));
    if (err == KErrNotFound || err == KErrPathNotFound)
        {
        if (!iHistoryFailShown)
            CEikonEnv::Static()->InfoMsg(_L("PulinaTls.exe puuttuu: ei historiaa"));
        iHistoryFailShown = ETrue;
        }
    else
        User::LeaveIfError(err);
    }

void CPulinaView::HistoryDoneL(const TDesC8& aBody)
    {
    UpdateNow();
    TInt n = pu_history(iCore, 0, (const char*)aBody.Ptr(), aBody.Length(), UtcOffset());
    AfterCoreL();
    if (n < 0)
        CEikonEnv::Static()->InfoMsg(_L("Historiaa ei voitu lukea"));
    else if (n > 0)
        {
        TBuf<40> info;
        info.Format(_L("Historiaa %d rivi\xE4"), n);
        CEikonEnv::Static()->InfoMsg(info);
        }
    }

// Told once per run: on a flaky link it would come at every reconnect.
// aStep is the last line of PulinaTls.exe's history.log ("dns -5120"), or empty
void CPulinaView::HistoryFailedL(TInt aError, const TDesC& aStep)
    {
    if (iHistoryFailShown)
        return;
    iHistoryFailShown = ETrue;
    TBuf<100> info;
    if (aError == KErrDied)
        info = _L("Historiahaku kaatui (PulinaTls.exe)");
    else if (aError < 0)
        {
        TBuf<40> why;
        ErrorText(why, aError);
        info.Format(_L("Historiaa ei saatu: %S"), &why);
        }
    else
        info.Format(_L("Historiaa ei saatu (TLS %d)"), aError);
    if (aStep.Length() > 0 && info.Length() + aStep.Length() + 3 <= info.MaxLength())
        {
        info.Append(_L(" ["));
        info.Append(aStep);
        info.Append(']');
        }
    CEikonEnv::Static()->InfoMsg(info);
    }

void CPulinaView::ConnDataL(const TDesC8& aData)
    {
    for (TInt i = 0; i < aData.Length(); i++)
        iEntropy = (iEntropy << 5) + (iEntropy >> 27) + aData[i] + User::TickCount();
    UpdateNow();
    pu_input(iCore, (const char*)aData.Ptr(), aData.Length());
    AfterCoreL();
    }

void CPulinaView::ConnTickL()
    {
    UpdateNow();
    if (pu_tick(iCore))
        iConn->Restart(KErrTimedOut);
    // A new day: "T\xE4n\xE4\xE4n" becomes "Eilen"
    TInt day = (TInt)(iCore->now / 86400);
    if (day != iDay)
        {
        iDay = day;
        RelayoutL();
        DrawDeferred();
        }
    AfterCoreL();
    }
