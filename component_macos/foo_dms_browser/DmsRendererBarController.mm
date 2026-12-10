#include "SDK/foobar2000.h"

#import "DmsRendererBarController.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "DmsConfig.hpp"
#include "DmsRendererSession.hpp"
#include "component/RendererQueue.hpp"
#include "ssdp/SsdpDiscovery.hpp"
#include "upnp/DidlLiteParser.hpp"
#include "upnp/UpnpTime.hpp"

namespace {

constexpr NSTimeInterval kPollInterval = 1.0;

// Renderer popup item tags.
enum : NSInteger { kTagRenderer = 0, kTagNone = 1, kTagDiscover = 2, kTagManual = 3 };
constexpr int kVolumePollEvery = 5; // volume changes rarely; poll it less

// Separate from the browser's worker queue (ADR-017): transport commands
// and polls must not wait behind a long recursive browse.
dispatch_queue_t rendererQueue() {
    static dispatch_queue_t queue;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        queue = dispatch_queue_create("org.foo-dms-browser.renderer", DISPATCH_QUEUE_SERIAL);
    });
    return queue;
}

NSString* toNS(const std::string& s) { return [NSString stringWithUTF8String:s.c_str()] ?: @""; }

NSString* describeRendererError() {
    try {
        throw;
    } catch (const upnp::SoapFaultException& e) {
        return [NSString stringWithFormat:@"Renderer 拒絕（SOAP fault %d）：%s", e.faultCode,
                                          e.faultString.c_str()];
    } catch (const upnp::ServiceNotFoundException& e) {
        return [NSString stringWithFormat:@"不是 Renderer（或對方未啟用 Renderer）：%s", e.what()];
    } catch (const upnp::HttpException& e) {
        if (e.statusCode < 0) return [NSString stringWithFormat:@"連線失敗：%s", e.what()];
        return [NSString stringWithFormat:@"HTTP %d：%s", e.statusCode, e.what()];
    } catch (const std::exception& e) {
        return [NSString stringWithFormat:@"%s", e.what()];
    } catch (...) {
        return @"未知錯誤";
    }
}

// 401 Invalid Action / 602 Optional Action Not Implemented.
bool isUnsupportedActionFault() {
    try {
        throw;
    } catch (const upnp::SoapFaultException& e) {
        return e.faultCode == 401 || e.faultCode == 602;
    } catch (...) {
        return false;
    }
}

struct PollResult {
    upnp::TransportInfo transport;
    upnp::PositionInfo position;
    std::optional<unsigned> volume;
};

NSString* formatTime(std::optional<double> seconds) {
    if (!seconds) return @"--:--";
    long total = (long)*seconds;
    if (total >= 3600)
        return [NSString stringWithFormat:@"%ld:%02ld:%02ld", total / 3600, total % 3600 / 60,
                                          total % 60];
    return [NSString stringWithFormat:@"%ld:%02ld", total / 60, total % 60];
}

NSString* stateLabel(upnp::TransportState state) {
    switch (state) {
        case upnp::TransportState::Playing: return @"播放中";
        case upnp::TransportState::PausedPlayback: return @"已暫停";
        case upnp::TransportState::Stopped: return @"已停止";
        case upnp::TransportState::Transitioning: return @"緩衝中…";
        case upnp::TransportState::NoMediaPresent: return @"無曲目";
        default: return @"";
    }
}

NSImage* symbol(NSString* name, NSString* description) {
    return [NSImage imageWithSystemSymbolName:name accessibilityDescription:description];
}

} // namespace

@implementation DmsRendererBarController {
    NSPopUpButton* _rendererPopup;
    NSButton* _previousButton;
    NSButton* _playPauseButton;
    NSButton* _stopButton;
    NSButton* _nextButton;
    NSSlider* _positionSlider;
    NSTextField* _timeLabel;
    NSSlider* _volumeSlider;
    NSTextField* _infoLabel;

    std::vector<component::ServerEntry> _renderers; // popup order
    std::shared_ptr<dms::RendererSession> _session;
    component::RendererQueue _queue;
    component::HaltWatch _haltWatch;
    NSString* _notice; // shown after the state until the next command
    NSTimer* _pollTimer;
    BOOL _pollInFlight;
    int _pollCount;
    NSInteger _generation;        // bumped on renderer switch
    NSInteger _commandGeneration; // bumped per command; older polls are stale
    NSInteger _playToGeneration;  // bumped by Stop and each Play To
    BOOL _discovering;
    upnp::TransportState _lastState;
    std::optional<double> _lastRelTime;
}

- (NSInteger)rendererGeneration {
    return _generation;
}

- (NSString*)rendererName {
    if (!_session) return nil;
    // Match by URL, not popup index: the popup has a placeholder item
    // before the renderers (Codex review on #35).
    const std::string& url = _session->descriptionUrl();
    for (const auto& r : _renderers) {
        if (r.url == url && !r.name.empty()) return toNS(r.name);
    }
    return toNS(url);
}

#pragma mark - View

- (NSButton*)transportButton:(NSString*)symbolName
                 description:(NSString*)description
                      action:(SEL)action {
    NSButton* button = [NSButton buttonWithImage:symbol(symbolName, description)
                                          target:self
                                          action:action];
    button.bezelStyle = NSBezelStyleTexturedRounded;
    button.toolTip = description;
    return button;
}

- (void)loadView {
    _rendererPopup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    _rendererPopup.target = self;
    _rendererPopup.action = @selector(onRendererSelected:);
    [_rendererPopup setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                             forOrientation:NSLayoutConstraintOrientationHorizontal];

    _previousButton = [self transportButton:@"backward.end.fill" description:@"上一首"
                                     action:@selector(onPrevious:)];
    _playPauseButton = [self transportButton:@"play.fill" description:@"播放 / 暫停"
                                      action:@selector(onPlayPause:)];
    _stopButton = [self transportButton:@"stop.fill" description:@"停止" action:@selector(onStop:)];
    _nextButton = [self transportButton:@"forward.end.fill" description:@"下一首"
                                 action:@selector(onNext:)];

    _positionSlider = [NSSlider sliderWithValue:0 minValue:0 maxValue:1 target:self
                                         action:@selector(onSeek:)];
    _positionSlider.continuous = NO;
    [_positionSlider.widthAnchor constraintGreaterThanOrEqualToConstant:120].active = YES;
    // The position slider takes the spare width; the popup shrinks first.
    [_positionSlider setContentHuggingPriority:NSLayoutPriorityDefaultLow - 1
                                forOrientation:NSLayoutConstraintOrientationHorizontal];

    _timeLabel = [NSTextField labelWithString:@"--:-- / --:--"];
    _timeLabel.font = [NSFont monospacedDigitSystemFontOfSize:[NSFont smallSystemFontSize]
                                                       weight:NSFontWeightRegular];

    _volumeSlider = [NSSlider sliderWithValue:0 minValue:0 maxValue:100 target:self
                                       action:@selector(onVolume:)];
    _volumeSlider.continuous = NO;
    _volumeSlider.toolTip = @"音量";
    [_volumeSlider.widthAnchor constraintEqualToConstant:120].active = YES;

    _infoLabel = [NSTextField labelWithString:@""];
    _infoLabel.font = [NSFont systemFontOfSize:[NSFont smallSystemFontSize]];
    _infoLabel.textColor = [NSColor secondaryLabelColor];
    _infoLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    [_infoLabel setContentCompressionResistancePriority:1
                                         forOrientation:NSLayoutConstraintOrientationHorizontal];

    // Row 1: which renderer and its volume. Row 2: transport and position.
    // One row was too cramped at the default window width.
    NSTextField* label = [NSTextField labelWithString:@"Renderer："];
    [_rendererPopup.widthAnchor constraintGreaterThanOrEqualToConstant:160].active = YES;
    [_rendererPopup setContentHuggingPriority:NSLayoutPriorityDefaultLow - 1
                               forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSImageView* speaker = [NSImageView imageViewWithImage:symbol(@"speaker.wave.2", @"音量")];
    NSStackView* rendererRow =
        [NSStackView stackViewWithViews:@[ label, _rendererPopup, speaker, _volumeSlider ]];
    rendererRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    rendererRow.spacing = 6;
    [rendererRow setCustomSpacing:16 afterView:_rendererPopup];

    NSStackView* transportRow = [NSStackView stackViewWithViews:@[
        _previousButton, _playPauseButton, _stopButton, _nextButton, _positionSlider, _timeLabel
    ]];
    transportRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    transportRow.spacing = 8;
    [transportRow setCustomSpacing:16 afterView:_nextButton];

    NSStackView* stack =
        [NSStackView stackViewWithViews:@[ rendererRow, transportRow, _infoLabel ]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 6;
    [rendererRow.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
    [transportRow.widthAnchor constraintEqualToAnchor:stack.widthAnchor].active = YES;
    [_infoLabel.widthAnchor constraintLessThanOrEqualToAnchor:stack.widthAnchor].active = YES;
    // NSStackView resists clipping at required priority by default, so a
    // long error message widened the whole bar past the window instead
    // of truncating.
    for (NSStackView* view in @[ stack, rendererRow, transportRow ]) {
        [view setClippingResistancePriority:NSLayoutPriorityDefaultLow
                             forOrientation:NSLayoutConstraintOrientationHorizontal];
    }
    self.view = stack;

    [self reloadRendererPopupSelectingUrl:dms::loadSelectedRendererUrl()];
}

- (void)viewDidAppear {
    [super viewDidAppear];
    [self startPolling];
}

- (void)viewDidDisappear {
    [super viewDidDisappear];
    // An active queue is driven only by these polls: keep them running
    // while the browser is closed or hidden, or playback would stop after
    // the current (or prequeued) track (Codex review on #35). The timer
    // stops itself once the queue ends; see pollTick.
    if (!_queue.active()) [self stopPolling];
}

- (void)stopPolling {
    [_pollTimer invalidate];
    _pollTimer = nil;
}

- (void)pollTick {
    if (self.view.window == nil && !_queue.active()) {
        [self stopPolling];
        return;
    }
    [self pollNow];
}

#pragma mark - Renderer selection

// Rebuilds the popup from the remembered renderers and selects url
// ("" selects 未選擇). Does not connect.
- (void)rebuildPopupSelectingUrl:(const std::string&)url {
    _renderers = dms::loadRenderers();
    NSMenu* menu = _rendererPopup.menu;
    [menu removeAllItems];
    _rendererPopup.autoenablesItems = NO;

    NSMenuItem* none = [[NSMenuItem alloc] initWithTitle:@"（未選擇）" action:nil keyEquivalent:@""];
    none.tag = kTagNone;
    [menu addItem:none];
    NSInteger selected = 0;
    for (const auto& r : _renderers) {
        NSString* title = toNS(r.name);
        if (title.length == 0) title = toNS(r.url);
        NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
        item.tag = kTagRenderer;
        item.representedObject = toNS(r.url);
        item.toolTip = toNS(r.url);
        [menu addItem:item];
        if (!url.empty() && r.url == url) selected = menu.numberOfItems - 1;
    }
    [menu addItem:[NSMenuItem separatorItem]];
    NSMenuItem* discover = [[NSMenuItem alloc]
        initWithTitle:(_discovering ? @"搜尋中…" : @"搜尋網路上的 Renderer")
               action:nil
        keyEquivalent:@""];
    discover.tag = kTagDiscover;
    discover.enabled = !_discovering;
    [menu addItem:discover];
    NSMenuItem* manual = [[NSMenuItem alloc] initWithTitle:@"手動輸入 Renderer URL…" action:nil
                                             keyEquivalent:@""];
    manual.tag = kTagManual;
    [menu addItem:manual];
    [_rendererPopup selectItemAtIndex:selected];
}

- (std::string)activeUrl {
    return _session ? _session->descriptionUrl() : std::string();
}

- (void)reloadRendererPopupSelectingUrl:(const std::string&)url {
    [self rebuildPopupSelectingUrl:url];
    // A remembered URL that is no longer in the list selects 未選擇.
    NSMenuItem* selected = _rendererPopup.selectedItem;
    [self connectToUrl:(selected.tag == kTagRenderer ? url : std::string())];
}

- (void)onRendererSelected:(id)sender {
    NSMenuItem* item = _rendererPopup.selectedItem;
    switch (item.tag) {
        case kTagNone:
            [self connectToUrl:""];
            dms::saveSelectedRendererUrl("");
            break;
        case kTagRenderer: {
            std::string url = [(NSString*)item.representedObject UTF8String] ?: "";
            [self connectToUrl:url];
            dms::saveSelectedRendererUrl(url);
            break;
        }
        case kTagDiscover:
            [self restoreSelection];
            [self discover];
            break;
        case kTagManual:
            [self restoreSelection];
            [self promptForUrl];
            break;
    }
}

// Puts the popup back on the active renderer after a command item.
- (void)restoreSelection {
    [self rebuildPopupSelectingUrl:[self activeUrl]];
}

- (void)rememberRendererUrl:(const std::string&)url name:(const std::string&)name {
    auto renderers = dms::loadRenderers();
    bool found = false;
    for (auto& r : renderers) {
        if (r.url == url) {
            if (!name.empty()) r.name = name;
            found = true;
        }
    }
    if (!found) renderers.push_back({name, url});
    dms::saveRenderers(renderers);
}

- (void)connectToUrl:(const std::string&)url {
    ++_generation;
    ++_commandGeneration;
    _queue.clear();
    _haltWatch.cancel();
    _notice = nil;
    _lastState = upnp::TransportState::Unknown;
    _lastRelTime.reset();
    _session = url.empty() ? nullptr : std::make_shared<dms::RendererSession>(url);
    [self updateControlsEnabled];
    [self showState:nil position:nil];
    _infoLabel.stringValue = url.empty() ? @"選擇 Renderer 後，可在曲目右鍵選「在 Renderer 上播放」"
                                         : @"連線中…";
    _infoLabel.toolTip = nil;
    if (!_session) return;

    auto session = _session;
    const NSInteger generation = _generation;
    dispatch_async(rendererQueue(), ^{
        NSString* error = nil;
        try {
            session->connectIfNeeded();
        } catch (...) {
            error = describeRendererError();
            FB2K_console_formatter() << "DMS Browser: renderer connect \""
                                     << session->descriptionUrl().c_str()
                                     << "\" failed: " << error.UTF8String;
        }
        const bool nextSupported = session->nextSupported();
        const std::string name = session->friendlyName();
        dispatch_async(dispatch_get_main_queue(), ^{
            if (generation != _generation) return;
            if (error) {
                _infoLabel.stringValue = error;
                _infoLabel.toolTip = error; // full text when truncated
                return;
            }
            _queue.setNextSupported(nextSupported);
            _infoLabel.stringValue = [NSString stringWithFormat:@"已連線：%@", toNS(name)];
            [self rememberRendererUrl:session->descriptionUrl() name:name];
            [self rebuildPopupSelectingUrl:[self activeUrl]];
            [self pollNow];
        });
    });
}

- (void)discover {
    if (_discovering) return;
    _discovering = YES;
    [self rebuildPopupSelectingUrl:[self activeUrl]];
    _infoLabel.stringValue = @"正在用 SSDP 搜尋 Renderer…";

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        std::vector<component::ServerEntry> found;
        NSString* error = nil;
        try {
            auto responses = upnp::SsdpDiscovery().search(upnp::kSsdpMediaRenderer);
            upnp::HttpClient http(upnp::HttpClient::Options{.timeoutSeconds = 5,
                                                            .connectTimeoutSeconds = 3});
            for (const auto& r : responses) {
                bool seen = false;
                for (const auto& f : found) seen = seen || f.url == r.location;
                if (seen) continue;
                std::string name;
                try {
                    auto response = http.get(r.location);
                    if (response.statusCode == 200) {
                        name = upnp::DeviceDescriptionParser::parseDeviceInfo(response.body)
                                   .friendlyName;
                    }
                } catch (const std::exception&) {
                    // Keep the URL as the name.
                }
                found.push_back({name, r.location});
            }
        } catch (...) {
            error = describeRendererError();
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            _discovering = NO;
            for (const auto& f : found) [self rememberRendererUrl:f.url name:f.name];
            [self rebuildPopupSelectingUrl:[self activeUrl]];
            if (error) {
                _infoLabel.stringValue = [NSString stringWithFormat:@"搜尋失敗：%@", error];
            } else if (found.empty()) {
                _infoLabel.stringValue =
                    @"沒有找到 Renderer（對方是否已啟用 Renderer？也可以手動輸入 URL）";
            } else {
                _infoLabel.stringValue = [NSString
                    stringWithFormat:@"找到 %zu 個 Renderer，已加入選單", found.size()];
            }
        });
    });
}

- (void)promptForUrl {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = @"Renderer device description URL";
    alert.informativeText = @"例如 http://192.168.1.20:2333/DeviceDescription.xml";
    [alert addButtonWithTitle:@"連線"];
    [alert addButtonWithTitle:@"取消"];
    NSTextField* field = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, 360, 24)];
    alert.accessoryView = field;
    alert.window.initialFirstResponder = field;
    if ([alert runModal] != NSAlertFirstButtonReturn) return;
    std::string url = component::trimWhitespace(field.stringValue.UTF8String ?: "");
    if (url.empty()) return;
    [self rememberRendererUrl:url name:""];
    dms::saveSelectedRendererUrl(url);
    [self reloadRendererPopupSelectingUrl:url];
}

#pragma mark - Polling

- (void)startPolling {
    [_pollTimer invalidate];
    __weak DmsRendererBarController* weakSelf = self;
    _pollTimer = [NSTimer scheduledTimerWithTimeInterval:kPollInterval
                                                 repeats:YES
                                                   block:^(NSTimer* timer) {
                                                       DmsRendererBarController* bar = weakSelf;
                                                       if (bar == nil) {
                                                           [timer invalidate];
                                                           return;
                                                       }
                                                       [bar pollTick];
                                                   }];
}

- (void)pollNow {
    if (!_session || _pollInFlight) return;
    _pollInFlight = YES;
    auto session = _session;
    const NSInteger generation = _generation;
    const NSInteger commandGeneration = _commandGeneration;
    const bool withVolume = (_pollCount++ % kVolumePollEvery) == 0;

    dispatch_async(rendererQueue(), ^{
        PollResult result;
        NSString* error = nil;
        try {
            auto& avt = session->client().avTransport();
            result.transport = avt.getTransportInfo();
            result.position = avt.getPositionInfo();
            if (withVolume) {
                if (auto* rc = session->client().renderingControl()) {
                    try {
                        result.volume = rc->getVolume();
                    } catch (const upnp::UpnpException&) {
                        // Volume is optional; ignore.
                    }
                }
            }
        } catch (...) {
            error = describeRendererError();
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            _pollInFlight = NO;
            if (generation != _generation) return;
            if (error) {
                _infoLabel.stringValue = error;
                return;
            }
            // A poll started before the latest command may describe the
            // state before it took effect; using it could misread a
            // takeover or an end of track.
            if (commandGeneration != _commandGeneration) return;
            [self applyPoll:result];
        });
    });
}

- (void)applyPoll:(const PollResult&)result {
    _lastState = result.transport.state;
    _lastRelTime = result.position.relTime;
    [self showState:&result.transport position:&result.position];
    if (result.volume) _volumeSlider.integerValue = (NSInteger)*result.volume;

    const bool wasActive = _queue.active();
    component::QueueCommand command =
        _queue.onPoll({result.transport.state, result.position.trackUri});
    if (wasActive && !_queue.active() && _queue.rejected()) {
        [self showNotice:@"Renderer 正在播放自己的曲目，沒有接受這次播放。請先在對方停止播放"];
    }
    switch (_haltWatch.onPoll(result.transport.state)) {
        case component::HaltWatch::Kind::Pause:
            [self showNotice:@"Renderer 回應成功但沒有暫停"];
            break;
        case component::HaltWatch::Kind::Stop:
            [self showNotice:@"Renderer 回應成功但沒有停止"];
            break;
        case component::HaltWatch::Kind::None:
            break;
    }
    [self execute:command];
}

// A remark about the renderer's behaviour, kept in the info line (and its
// tooltip, since the line truncates) until the next command.
- (void)showNotice:(NSString*)notice {
    _notice = notice;
    FB2K_console_formatter() << "DMS Browser: " << notice.UTF8String;
    [self applyNotice];
}

- (void)applyNotice {
    if (_notice.length == 0) return;
    _infoLabel.stringValue = [NSString stringWithFormat:@"%@｜%@", _notice, _infoLabel.stringValue];
    _infoLabel.toolTip = _infoLabel.stringValue;
}

- (void)showState:(const upnp::TransportInfo*)transport
         position:(const upnp::PositionInfo*)position {
    BOOL playing = transport && (transport->state == upnp::TransportState::Playing ||
                                 transport->state == upnp::TransportState::Transitioning);
    _playPauseButton.image = playing ? symbol(@"pause.fill", @"暫停") : symbol(@"play.fill", @"播放");

    std::optional<double> rel = position ? position->relTime : std::nullopt;
    std::optional<double> duration = position ? position->trackDuration : std::nullopt;
    _timeLabel.stringValue =
        [NSString stringWithFormat:@"%@ / %@", formatTime(rel), formatTime(duration)];
    // Leave the slider alone while the user is dragging it.
    if ((NSEvent.pressedMouseButtons & 1) == 0) {
        _positionSlider.maxValue = duration && *duration > 0 ? *duration : 1;
        _positionSlider.doubleValue = rel ? *rel : 0;
        _positionSlider.enabled = _session && duration && *duration > 0;
    }
    if (!transport) return;

    NSString* title = nil;
    if (auto index = _queue.currentIndex()) {
        title = toNS(_queue.entries()[*index].title);
    }
    if (title.length == 0 && position && !position->trackMetadata.empty() &&
        position->trackMetadata != "NOT_IMPLEMENTED") {
        try {
            auto objects = upnp::DidlLiteParser::parse(position->trackMetadata);
            if (!objects.empty()) title = toNS(objects.front().title);
        } catch (const upnp::UpnpException&) {
        }
    }
    NSString* state = stateLabel(transport->state);
    if (state.length == 0) state = toNS(transport->rawState);
    NSString* queueInfo = @"";
    if (auto index = _queue.currentIndex()) {
        queueInfo = [NSString stringWithFormat:@"（佇列 %zu/%zu）", *index + 1,
                                               _queue.entries().size()];
    }
    _infoLabel.stringValue = title.length > 0
        ? [NSString stringWithFormat:@"%@：%@%@", state, title, queueInfo]
        : state;
    _infoLabel.toolTip = nil;
    [self applyNotice];
}

- (void)updateControlsEnabled {
    BOOL enabled = _session != nullptr;
    for (NSControl* control in @[ _previousButton, _playPauseButton, _stopButton, _nextButton,
                                  _volumeSlider ]) {
        control.enabled = enabled;
    }
    _positionSlider.enabled = NO;
}

#pragma mark - Commands

// Runs one blocking renderer call off the main thread; errors are shown
// in the info line and logged. `onFault` (main thread) sees the error
// text and whether it was an unsupported-action fault.
- (void)run:(void (^)(dms::RendererSession& session))body
      label:(NSString*)label
    onFault:(void (^)(BOOL unsupported))onFault {
    if (!_session) return;
    ++_commandGeneration;
    _notice = nil;
    _haltWatch.cancel();
    auto session = _session;
    const NSInteger generation = _generation;
    dispatch_async(rendererQueue(), ^{
        NSString* error = nil;
        BOOL unsupported = NO;
        try {
            body(*session);
        } catch (...) {
            error = describeRendererError();
            unsupported = isUnsupportedActionFault();
            FB2K_console_formatter() << "DMS Browser: renderer " << label.UTF8String
                                     << " failed: " << error.UTF8String;
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            if (generation != _generation) return;
            if (error) {
                if (onFault) onFault(unsupported);
                _infoLabel.stringValue = [NSString stringWithFormat:@"%@失敗：%@", label, error];
            }
            [self pollNow];
        });
    });
}

- (void)execute:(component::QueueCommand)command {
    using Type = component::QueueCommand::Type;
    if (command.type == Type::None) return;
    if (command.index >= _queue.entries().size() && command.type != Type::SeekToStart) return;

    if (command.type == Type::PlayEntry) {
        component::QueueEntry entry = _queue.entries()[command.index];
        [self run:^(dms::RendererSession& session) {
                auto& avt = session.client().avTransport();
                // Drop a track we prequeued earlier: otherwise, after a user
                // Next or a new queue, the renderer may still advance to it
                // when this entry ends (Codex review on #35). Best effort,
                // since some renderers reject an empty NextURI.
                if (session.nextSupported()) {
                    try {
                        avt.setNextAVTransportUri("", "");
                    } catch (const upnp::UpnpException&) {
                    }
                }
                avt.setAVTransportUri(entry.uri, entry.metadata);
                avt.play();
            }
              label:@"播放"
            onFault:nil];
    } else if (command.type == Type::SetNext) {
        component::QueueEntry entry = _queue.entries()[command.index];
        [self run:^(dms::RendererSession& session) {
                session.client().avTransport().setNextAVTransportUri(entry.uri, entry.metadata);
            }
              label:@"預排下一首"
            onFault:^(BOOL unsupported) {
                // Fall back to stop-and-push advancing (ADR-018 §6).
                if (unsupported) _queue.setNextSupported(false);
            }];
    } else if (command.type == Type::SeekToStart) {
        [self run:^(dms::RendererSession& session) {
                session.client().avTransport().seek(upnp::SeekUnit::RelTime, 0);
            }
              label:@"回到曲首"
            onFault:nil];
    }
}

- (void)playObjects:(std::vector<upnp::UpnpObject>)objects
         startIndex:(size_t)startIndex
             report:(void (^)(NSString* text))report {
    if (!_session) {
        report(@"請先在下方選擇 Renderer");
        return;
    }
    auto session = _session;
    const NSInteger generation = _generation;
    // A later Stop or Play To cancels this one while it is being prepared
    // (Codex review on #35).
    const NSInteger playToGeneration = ++_playToGeneration;
    NSString* name = self.rendererName;
    dispatch_async(rendererQueue(), ^{
        // Map startIndex (into objects) to the matching entry index: the
        // first playable object at or after it.
        std::vector<component::QueueEntry> entries;
        size_t skipped = 0;
        size_t entryStart = 0;
        NSString* error = nil;
        try {
            std::vector<upnp::UpnpObject> before(
                objects.begin(), objects.begin() + std::min(startIndex, objects.size()));
            size_t skippedBefore = 0;
            entryStart = session->makeEntries(before, skippedBefore).size();
            entries = session->makeEntries(objects, skipped);
        } catch (...) {
            error = describeRendererError();
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            if (generation != _generation || playToGeneration != _playToGeneration) return;
            if (error) {
                report(error);
                return;
            }
            if (entries.empty()) {
                report([NSString stringWithFormat:@"「%@」不支援這些曲目的格式，沒有可播放的項目",
                                                  name]);
                return;
            }
            const size_t count = entries.size();
            if (entryStart >= count) {
                // Only tracks before the selection are playable: do not
                // start one the user did not pick (Codex review on #35).
                report([NSString stringWithFormat:
                           @"「%@」不支援所選曲目及其後曲目的格式，沒有可播放的項目", name]);
                return;
            }
            component::QueueCommand command = _queue.replace(std::move(entries), entryStart);
            [self execute:command];
            NSString* skippedText = skipped > 0
                ? [NSString stringWithFormat:@"，略過 %zu 首（Renderer 不支援其格式）", skipped]
                : @"";
            report([NSString stringWithFormat:@"在「%@」上播放 %zu 首%@", name, count, skippedText]);
        });
    });
}

#pragma mark - Transport actions

- (void)onPlayPause:(id)sender {
    if (_lastState == upnp::TransportState::Playing ||
        _lastState == upnp::TransportState::Transitioning) {
        [self run:^(dms::RendererSession& s) { s.client().avTransport().pause(); }
              label:@"暫停"
            onFault:nil];
        _haltWatch.expect(component::HaltWatch::Kind::Pause);
    } else {
        _queue.userResumed();
        [self run:^(dms::RendererSession& s) { s.client().avTransport().play(); }
              label:@"播放"
            onFault:nil];
    }
}

- (void)onStop:(id)sender {
    ++_playToGeneration; // a pending Play To must not start after this Stop
    _queue.userStopped();
    [self run:^(dms::RendererSession& s) { s.client().avTransport().stop(); }
          label:@"停止"
        onFault:nil];
    _haltWatch.expect(component::HaltWatch::Kind::Stop);
}

- (void)onNext:(id)sender {
    if (_queue.active()) {
        [self execute:_queue.userNext()];
        return;
    }
    // Not our queue: let the renderer advance whatever it is playing.
    [self run:^(dms::RendererSession& s) { s.client().avTransport().next(); }
          label:@"下一首"
        onFault:nil];
}

- (void)onPrevious:(id)sender {
    if (_queue.active()) {
        [self execute:_queue.userPrevious(_lastRelTime)];
        return;
    }
    [self run:^(dms::RendererSession& s) { s.client().avTransport().previous(); }
          label:@"上一首"
        onFault:nil];
}

- (void)onSeek:(id)sender {
    const double target = _positionSlider.doubleValue;
    [self run:^(dms::RendererSession& s) {
            s.client().avTransport().seek(upnp::SeekUnit::RelTime, target);
        }
          label:@"跳轉"
        onFault:nil];
}

- (void)onVolume:(id)sender {
    const unsigned volume = (unsigned)_volumeSlider.integerValue;
    [self run:^(dms::RendererSession& s) {
            auto* rc = s.client().renderingControl();
            if (!rc) throw upnp::ServiceNotFoundException("Renderer 沒有 RenderingControl 服務");
            rc->setVolume(volume);
        }
          label:@"調整音量"
        onFault:nil];
}

@end
