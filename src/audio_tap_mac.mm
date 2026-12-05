// "System Audio" on macOS: a CoreAudio process tap on everything the Mac
// plays (macOS 14.2+), read through a private aggregate device. The first
// use asks for the "System Audio Recording" permission
// (NSAudioCaptureUsageDescription in Info.plist).
#include "audio.h"

#import <AudioToolbox/AudioToolbox.h>
#import <CoreAudio/AudioHardware.h>
#import <CoreAudio/AudioHardwareTapping.h>
#import <CoreAudio/CATapDescription.h>
#import <Foundation/Foundation.h>

#include <vector>

namespace {
AudioObjectID g_tap = kAudioObjectUnknown;
AudioObjectID g_aggregate = kAudioObjectUnknown;
AudioDeviceIOProcID g_proc = nullptr;
TapCallback g_cb;

NSString* defaultOutputUID() {
    AudioObjectPropertyAddress addr{kAudioHardwarePropertyDefaultSystemOutputDevice, kAudioObjectPropertyScopeGlobal,
                                    kAudioObjectPropertyElementMain};
    AudioObjectID dev = kAudioObjectUnknown;
    UInt32 size = sizeof dev;
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, nullptr, &size, &dev) != noErr) return nil;
    addr.mSelector = kAudioDevicePropertyDeviceUID;
    CFStringRef uid = nullptr;
    size = sizeof uid;
    if (AudioObjectGetPropertyData(dev, &addr, 0, nullptr, &size, &uid) != noErr || !uid) return nil;
    return (__bridge_transfer NSString*)uid;
}
} // namespace

bool macSystemTapSupported() {
    if (@available(macOS 14.2, *)) return true;
    return false;
}

bool macStartSystemTap(TapCallback cb, double& sampleRate, std::string& error) {
    if (@available(macOS 14.2, *)) {
        @autoreleasepool {
            macStopSystemTap();
            CATapDescription* desc = [[CATapDescription alloc] initStereoGlobalTapButExcludeProcesses:@[]];
            desc.name = @"PearLyrics System Audio";
            desc.privateTap = YES;
            desc.muteBehavior = CATapUnmuted;
            OSStatus st = AudioHardwareCreateProcessTap(desc, &g_tap);
            if (st != noErr) {
                error = "could not tap system audio (error " + std::to_string(st) + ")";
                return false;
            }
            NSString* outUID = defaultOutputUID();
            NSMutableDictionary* agg = [@{
                @kAudioAggregateDeviceNameKey : @"PearLyrics Tap",
                @kAudioAggregateDeviceUIDKey : [NSUUID UUID].UUIDString,
                @kAudioAggregateDeviceIsPrivateKey : @YES,
                @kAudioAggregateDeviceIsStackedKey : @NO,
                @kAudioAggregateDeviceTapAutoStartKey : @YES,
                @kAudioAggregateDeviceTapListKey : @[ @{
                    @kAudioSubTapDriftCompensationKey : @YES,
                    @kAudioSubTapUIDKey : desc.UUID.UUIDString,
                } ],
            } mutableCopy];
            if (outUID) {
                agg[@kAudioAggregateDeviceMainSubDeviceKey] = outUID;
                agg[@kAudioAggregateDeviceSubDeviceListKey] = @[ @{@kAudioSubDeviceUIDKey : outUID} ];
            }
            st = AudioHardwareCreateAggregateDevice((__bridge CFDictionaryRef)agg, &g_aggregate);
            if (st != noErr) {
                macStopSystemTap();
                error = "could not open system audio (error " + std::to_string(st) + ")";
                return false;
            }

            AudioStreamBasicDescription fmt{};
            UInt32 size = sizeof fmt;
            AudioObjectPropertyAddress addr{kAudioTapPropertyFormat, kAudioObjectPropertyScopeGlobal,
                                            kAudioObjectPropertyElementMain};
            if (AudioObjectGetPropertyData(g_tap, &addr, 0, nullptr, &size, &fmt) == noErr && fmt.mSampleRate > 0)
                sampleRate = fmt.mSampleRate;

            g_cb = std::move(cb);
            dispatch_queue_t queue = dispatch_queue_create("pearlyrics.tap", DISPATCH_QUEUE_SERIAL);
            st = AudioDeviceCreateIOProcIDWithBlock(
                &g_proc, g_aggregate, queue,
                ^(const AudioTimeStamp*, const AudioBufferList* in, const AudioTimeStamp*, AudioBufferList*,
                  const AudioTimeStamp*) {
                    if (!in || in->mNumberBuffers == 0 || !g_cb) return;
                    if (in->mNumberBuffers == 1) {
                        const AudioBuffer& b = in->mBuffers[0];
                        int ch = static_cast<int>(b.mNumberChannels ? b.mNumberChannels : 1);
                        int frames = static_cast<int>(b.mDataByteSize / sizeof(float) / static_cast<UInt32>(ch));
                        g_cb(static_cast<const float*>(b.mData), frames, ch);
                    } else {
                        // Non-interleaved: one buffer per channel.
                        int ch = static_cast<int>(in->mNumberBuffers);
                        int frames = static_cast<int>(in->mBuffers[0].mDataByteSize / sizeof(float));
                        static thread_local std::vector<float> tmp;
                        tmp.resize(static_cast<size_t>(frames * ch));
                        for (int c = 0; c < ch; c++) {
                            const float* src = static_cast<const float*>(in->mBuffers[c].mData);
                            for (int i = 0; i < frames; i++) tmp[static_cast<size_t>(i * ch + c)] = src ? src[i] : 0.f;
                        }
                        g_cb(tmp.data(), frames, ch);
                    }
                });
            if (st != noErr || (st = AudioDeviceStart(g_aggregate, g_proc)) != noErr) {
                macStopSystemTap();
                error = "could not start system audio (error " + std::to_string(st) + ")";
                return false;
            }
            return true;
        }
    }
    error = "system audio is not supported on this OS";
    return false;
}

void macStopSystemTap() {
    if (@available(macOS 14.2, *)) {
        if (g_aggregate != kAudioObjectUnknown && g_proc) {
            AudioDeviceStop(g_aggregate, g_proc);
            AudioDeviceDestroyIOProcID(g_aggregate, g_proc);
        }
        g_proc = nullptr;
        if (g_aggregate != kAudioObjectUnknown) AudioHardwareDestroyAggregateDevice(g_aggregate);
        g_aggregate = kAudioObjectUnknown;
        if (g_tap != kAudioObjectUnknown) AudioHardwareDestroyProcessTap(g_tap);
        g_tap = kAudioObjectUnknown;
    }
}
