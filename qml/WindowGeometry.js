.pragma library

// Window placement math shared by main.qml and tests/test_windowgeometry.cpp.
// Sizes and positions are device-independent pixels. `area` is the available
// (work) area of ONE screen, {x, y, width, height}, origin included: a
// monitor left of or above the primary has negative coordinates, and a top
// taskbar moves y away from 0. Never pass the virtual desktop size here.

// The auto-fit share of the work area a video window may take.
var fitShare = 0.9

// Video display size -> window size: one scale on both axes (independent
// minimum clamps would letterbox small, portrait and ultrawide video),
// never upscaled past 1:1 except to meet the window minimums, and capped at
// fitShare of the screen the window is on.
function fitSize(videoWidth, videoHeight, area, minWidth, minHeight) {
    const minimumScale = Math.max(minWidth / videoWidth, minHeight / videoHeight)
    const scale = Math.min(Math.max(1.0, minimumScale),
                           fitShare * area.width / videoWidth,
                           fitShare * area.height / videoHeight)
    return { width: Math.max(minWidth, Math.round(videoWidth * scale)),
             height: Math.max(minHeight, Math.round(videoHeight * scale)) }
}

// Top-left that keeps a width x height window fully inside `area`. A window
// larger than the area keeps its top-left corner (and so the caption) on it.
function clampPosition(x, y, width, height, area) {
    return { x: Math.max(area.x, Math.min(x, area.x + area.width - width)),
             y: Math.max(area.y, Math.min(y, area.y + area.height - height)) }
}

// Theater window size: the video column at the clip's own aspect, `chromeH`
// (caption + control band) above and below it, `dockW` beside it. When the
// screen limits one axis the other follows, so the clip never gets black
// bars; only the window minimum can still force some.
function theaterSize(baseWidth, dockW, chromeH, videoWidth, videoHeight, area, minWidth) {
    const aspect = videoWidth / videoHeight
    let column = Math.min(baseWidth, area.width - dockW)
    let height = Math.round(column / aspect)
    if (height > area.height - chromeH) {
        height = area.height - chromeH
        column = Math.min(column, Math.floor(height * aspect))
    }
    return { width: Math.max(minWidth, column + dockW), height: height + chromeH }
}

// Theater keeps the video where it was and grows the caption above it. The
// stored base is always the NORMAL window's top; the theater window top is
// derived from it and never goes above the work area. Converting a theater
// top back (user drag) must invert exactly, or each re-apply moves the
// window by the caption height.
function theaterTop(baseY, captionHeight, area) {
    return Math.max(area.y, baseY - captionHeight)
}
function theaterBaseY(windowY, captionHeight) {
    return windowY + captionHeight
}

// Drag-out of fullscreen/maximized: the caption stays reachable, while most
// of the window may hang off a side or the bottom (like native windows).
function keepCaptionReachable(x, y, width, area, margin) {
    return { x: Math.max(area.x - (width - 2 * margin), Math.min(x, area.x + area.width - margin)),
             y: Math.max(area.y, Math.min(y, area.y + area.height - margin)) }
}

// A restored rectangle (saved on quit, mini player exit) whose monitor may
// have changed meanwhile: shrink it to `area` and move it fully onto it.
function placeOnArea(rect, area) {
    const width = Math.min(rect.width, area.width), height = Math.min(rect.height, area.height)
    const pos = clampPosition(rect.x, rect.y, width, height, area)
    return { x: pos.x, y: pos.y, width: width, height: height }
}

// Index of the rectangle in `screens` ({x, y, width, height}) that overlaps
// `rect` the most, or -1 when none overlaps at least minW x minH.
function bestScreen(rect, screens, minW, minH) {
    let best = -1, bestArea = 0
    for (let i = 0; i < screens.length; ++i) {
        const s = screens[i]
        const w = Math.min(rect.x + rect.width, s.x + s.width) - Math.max(rect.x, s.x)
        const h = Math.min(rect.y + rect.height, s.y + s.height) - Math.max(rect.y, s.y)
        if (w >= minW && h >= minH && w * h > bestArea) {
            best = i
            bestArea = w * h
        }
    }
    return best
}

// Programmatic window moves come back through the native window as x/y
// change notifications, possibly several event turns later. Each axis keeps
// the values the app itself assigned (oldest first); a notification that
// matches one is an echo (it and anything older are dropped), anything else
// is a genuine user/OS move. No timing involved.
var echoTolerance = 1
var echoQueueLength = 4
function expectEcho(pending, value) {
    if (pending.length === 0 || pending[pending.length - 1] !== value)
        pending.push(value)
    while (pending.length > echoQueueLength)
        pending.shift()
}
function consumeEcho(pending, value) {
    for (let i = 0; i < pending.length; ++i) {
        if (Math.abs(pending[i] - value) <= echoTolerance) {
            pending.splice(0, i + 1)
            return true
        }
    }
    return false
}

// Leaving maximized lands in Windowed both for a plain restore and for a
// Windows snap (Win+Arrow, drag to an edge). Only a restore to the normal
// rectangle remembered before maximizing may take a pending fit; any other
// rectangle was chosen by the user or the OS.
function isRestoreOf(current, normal) {
    return !!normal
        && Math.abs(current.x - normal.x) <= 2 && Math.abs(current.y - normal.y) <= 2
        && Math.abs(current.width - normal.width) <= 2 && Math.abs(current.height - normal.height) <= 2
}

// Early re-fit: the display size changed again before the deadline set by
// the file's FIRST fit, the rectangle holding the fit (window, fullscreen
// or mini restore) still has the fitted size, and the change is not a
// rotation (width and height swapped). `fit` = {videoWidth, videoHeight,
// width, height}; `held` = that rectangle's current size or null.
function shouldRefit(fit, videoWidth, videoHeight, nowMs, deadlineMs, held) {
    if (!fit || !held || videoWidth <= 0 || videoHeight <= 0 || nowMs > deadlineMs)
        return false
    if (fit.videoWidth === videoWidth && fit.videoHeight === videoHeight)
        return false
    if (fit.videoWidth === videoHeight && fit.videoHeight === videoWidth)
        return false
    // Windows may round a requested size by a pixel (1920x1080 -> 1081).
    return Math.abs(held.width - fit.width) <= 2 && Math.abs(held.height - fit.height) <= 2
}
