// SPDX-License-Identifier: GPL-2.0-only
// Run with the system's osascript. Only our own windows and Metal buffers
// are touched. No screenshots, Accessibility permission or Apple events.
ObjC.import('Cocoa');

function running(bundle) {
    return Number($.NSRunningApplication.runningApplicationsWithBundleIdentifier(bundle).count)>0 ? 1 : 0;
}

function events(seconds) {
    $.NSRunLoop.currentRunLoop.runUntilDate($.NSDate.dateWithTimeIntervalSinceNow(seconds));
}

function desktop() {
    let phase = 1, opened = 0, resized = 0, toggles = 0;
    try {
        const app = $.NSApplication.sharedApplication;
        app.setActivationPolicy(1);
        const finder = running("com.apple.finder");
        const dock = running("com.apple.dock");
        const displays = Number($.NSScreen.screens.count);
        if (!(displays>0 && displays<=32)) throw Error();
        phase = 2;
        for (let i=0; i<3; ++i) {
            const box = $.NSMakeRect(0,0,520,210);
            const window = $.NSWindow.alloc.initWithContentRectStyleMaskBackingDefer(box,9,2,false);
            window.releasedWhenClosed = false;
            try {
                window.title = "ryxunx  ·  macOS Tahoe";
                const view = window.contentView;
                const title = $.NSTextField.labelWithString("AppKit   /   " + (i+1) + " of 3");
                title.font = $.NSFont.systemFontOfSize(25);
                title.frame = $.NSMakeRect(28,145,420,37);
                view.addSubview(title);
                const message = $.NSTextField.labelWithString("Checking window layout and control state");
                message.frame = $.NSMakeRect(28,101,450,27);
                view.addSubview(message);
                const button = $.NSButton.alloc.initWithFrame($.NSMakeRect(27,45,380,30));
                button.setButtonType(3);
                button.title = "Input check";
                view.addSubview(button);
                phase = 3;
                window.center;
                window.orderFrontRegardless;
                window.display;
                events(0.20);
                if (!window.isVisible || !(Number(window.windowNumber)>0)) throw Error();
                opened++;
                for (let w of [600,480,520]) {
                    phase = 4;
                    window.setContentSize($.NSMakeSize(w,210));
                    window.display;
                    events(0.09);
                    if (Math.abs(Number(view.bounds.size.width)-w)>0.5 ||
                        !Number.isFinite(Number(view.bounds.size.width))) throw Error();
                    resized++;
                    phase = 5;
                    const before = Number(button.state);
                    button.performClick(null);
                    events(0.04);
                    if (Number(button.state)!==1-before) throw Error();
                    toggles++;
                }
            } finally {
                window.orderOut(null);
                window.close;
                events(0.06);
            }
        }
        return "RX_TAHOE desktop displays="+displays+" finder="+finder+" dock="+dock+
            " windows="+opened+" resizes="+resized+" controls="+toggles;
    } catch (e) {
        return "RX_TAHOE desktop failed phase="+phase;
    }
}

function metal() {
    let phase=1;
    try {
        ObjC.import('Metal');
        if (typeof $.MTLCreateSystemDefaultDevice!=="function")
            ObjC.bindFunction('MTLCreateSystemDefaultDevice',['id',[]]);
        phase=2;
        const device = $.MTLCreateSystemDefaultDevice();
        if (!device || device.isNil()) return "RX_TAHOE metal unavailable";
        phase=3;
        const count=49152;
        const queue=device.newCommandQueue;
        const buffer=device.newBufferWithLengthOptions(count,0);
        const fills=[[0x55,"VVVV"],[0xff,"////"],[0,"AAAA"]];
        let wrong=0;
        for (let fill of fills) {
            phase=4;
            const commands=queue.commandBuffer;
            const encoder=commands.blitCommandEncoder;
            encoder.fillBufferRangeValue(buffer,$.NSMakeRange(0,count),fill[0]);
            encoder.endEncoding;
            commands.commit;
            commands.waitUntilCompleted;
            if (Number(commands.status)!==4) throw Error();
            phase=5;
            const data=$.NSData.dataWithBytesLength(buffer.contents,count);
            const encoded=ObjC.unwrap(data.base64EncodedStringWithOptions(0));
            if (encoded!==new Array(1+count/3).join(fill[1])) wrong++;
        }
        return "RX_TAHOE metal blits=3 bytes=147456 failed_passes="+wrong;
    } catch (e) {
        return "RX_TAHOE metal failed phase="+phase;
    }
}

function run(argv) {
    if (argv.length===1 && argv[0]==="desktop") return desktop();
    if (argv.length===1 && argv[0]==="metal") return metal();
    return "RX_TAHOE invalid";
}
