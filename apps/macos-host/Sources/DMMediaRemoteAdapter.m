#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// Dynamically resolved MediaRemote.framework symbols (no private linkage).
typedef void (*MRRegisterFn)(dispatch_queue_t queue);
typedef void (*MRGetNowPlayingInfoFn)(dispatch_queue_t queue, void (^completion)(CFDictionaryRef info));
typedef void (*MRGetIsPlayingFn)(dispatch_queue_t queue, void (^completion)(Boolean isPlaying));
typedef void (*MRGetNowPlayingClientFn)(dispatch_queue_t queue, void (^completion)(CFTypeRef client));
typedef CFStringRef (*MRClientGetStrFn)(CFTypeRef client);
typedef Boolean (*MRSendCommandFn)(uint32_t command, CFDictionaryRef options);
typedef void (*MRSetElapsedTimeFn)(double elapsedTime);

static void *g_mr_handle = NULL;
static MRRegisterFn g_register_fn = NULL;
static MRGetNowPlayingInfoFn g_get_info_fn = NULL;
static MRGetIsPlayingFn g_get_playing_fn = NULL;
static MRGetNowPlayingClientFn g_get_client_fn = NULL;
static MRClientGetStrFn g_client_bundle_id_fn = NULL;
static MRClientGetStrFn g_client_display_name_fn = NULL;
static MRSendCommandFn g_send_cmd_fn = NULL;
static MRSetElapsedTimeFn g_set_elapsed_fn = NULL;

static dispatch_queue_t g_work_queue = NULL;
static BOOL g_refresh_scheduled = NO;
static uint64_t g_last_artwork_hash = 0;

static uint64_t fnv1a64(const uint8_t *bytes, size_t len) {
    uint64_t h = 14695981039346656037ULL;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)bytes[i];
        h *= 1099511628211ULL;
    }
    return h == 0 ? 1ULL : h;
}

static void emit_json_line(NSDictionary *dict) {
    if (!dict || ![NSJSONSerialization isValidJSONObject:dict]) {
        return;
    }
    NSError *err = nil;
    NSData *json = [NSJSONSerialization dataWithJSONObject:dict options:0 error:&err];
    if (!json || err) {
        return;
    }
    fwrite(json.bytes, 1, json.length, stdout);
    fputc('\n', stdout);
    fflush(stdout);
}

static NSString *safe_string_from_object(id obj) {
    if ([obj isKindOfClass:[NSString class]]) {
        return (NSString *)obj;
    }
    return @"";
}

static void fetch_and_emit_state(BOOL forceArtwork) {
    if (!g_get_info_fn) {
        return;
    }
    g_get_info_fn(g_work_queue, ^(CFDictionaryRef infoRef) {
        NSDictionary *info = infoRef ? [(__bridge NSDictionary *)infoRef copy] : nil;

        void (^finishWith)(BOOL, NSString *, NSString *) = ^(BOOL isPlaying, NSString *bundleId, NSString *appName) {
            NSMutableDictionary *out = [NSMutableDictionary dictionaryWithCapacity:14];
            if (!info || info.count == 0) {
                g_last_artwork_hash = 0;
                out[@"empty"] = @YES;
                out[@"playing"] = @NO;
                out[@"title"] = @"";
                out[@"artist"] = @"";
                out[@"album"] = @"";
                out[@"bundleId"] = bundleId ?: @"";
                out[@"appName"] = appName ?: @"";
                out[@"duration"] = @(0.0);
                out[@"elapsedTime"] = @(0.0);
                out[@"playbackRate"] = @(0.0);
                out[@"timestamp"] = @(0.0);
                out[@"artworkHash"] = @(0ULL);
                emit_json_line(out);
                return;
            }

            NSString *title = safe_string_from_object(info[@"kMRMediaRemoteNowPlayingInfoTitle"]);
            NSString *artist = safe_string_from_object(info[@"kMRMediaRemoteNowPlayingInfoArtist"]);
            NSString *album = safe_string_from_object(info[@"kMRMediaRemoteNowPlayingInfoAlbum"]);

            NSNumber *durNum = [info[@"kMRMediaRemoteNowPlayingInfoDuration"] isKindOfClass:[NSNumber class]]
                ? info[@"kMRMediaRemoteNowPlayingInfoDuration"] : nil;
            NSNumber *elapsedNum = [info[@"kMRMediaRemoteNowPlayingInfoElapsedTime"] isKindOfClass:[NSNumber class]]
                ? info[@"kMRMediaRemoteNowPlayingInfoElapsedTime"] : nil;
            NSNumber *rateNum = [info[@"kMRMediaRemoteNowPlayingInfoPlaybackRate"] isKindOfClass:[NSNumber class]]
                ? info[@"kMRMediaRemoteNowPlayingInfoPlaybackRate"] : nil;
            NSDate *tsDate = [info[@"kMRMediaRemoteNowPlayingInfoTimestamp"] isKindOfClass:[NSDate class]]
                ? info[@"kMRMediaRemoteNowPlayingInfoTimestamp"] : nil;

            double duration = durNum ? durNum.doubleValue : 0.0;
            double elapsed = elapsedNum ? elapsedNum.doubleValue : 0.0;
            double rate = rateNum ? rateNum.doubleValue : (isPlaying ? 1.0 : 0.0);
            double tsEpoch = tsDate ? tsDate.timeIntervalSince1970 : [[NSDate date] timeIntervalSince1970];
            if (!isfinite(duration) || duration < 0.0) duration = 0.0;
            if (!isfinite(elapsed) || elapsed < 0.0) elapsed = 0.0;
            if (!isfinite(rate) || rate < 0.0) rate = 0.0;
            if (!isfinite(tsEpoch) || tsEpoch < 0.0) tsEpoch = 0.0;
            BOOL effectivePlaying = (isPlaying && (!rateNum || rate > 0.01)) || (rate > 0.01);

            out[@"empty"] = @(title.length == 0);
            out[@"playing"] = @(effectivePlaying);
            out[@"title"] = title;
            out[@"artist"] = artist;
            out[@"album"] = album;
            out[@"bundleId"] = bundleId ?: @"";
            out[@"appName"] = appName ?: @"";
            out[@"duration"] = @(duration);
            out[@"elapsedTime"] = @(elapsed);
            out[@"playbackRate"] = @(effectivePlaying ? (rate > 0.01 ? rate : 1.0) : 0.0);
            out[@"timestamp"] = @(tsEpoch);

            NSData *artData = [info[@"kMRMediaRemoteNowPlayingInfoArtworkData"] isKindOfClass:[NSData class]]
                ? info[@"kMRMediaRemoteNowPlayingInfoArtworkData"] : nil;
            if (artData && artData.length > 0) {
                uint64_t h = fnv1a64((const uint8_t *)artData.bytes, artData.length);
                out[@"artworkHash"] = @(h);
                if (forceArtwork || h != g_last_artwork_hash) {
                    g_last_artwork_hash = h;
                    out[@"artworkBase64"] = [artData base64EncodedStringWithOptions:0];
                }
            } else {
                g_last_artwork_hash = 0;
                out[@"artworkHash"] = @(0ULL);
            }

            emit_json_line(out);
        };

        void (^fetchClient)(BOOL) = ^(BOOL isPlaying) {
            if (!g_get_client_fn) {
                finishWith(isPlaying, @"", @"");
                return;
            }
            g_get_client_fn(g_work_queue, ^(CFTypeRef client) {
                NSString *bundleId = @"";
                NSString *appName = @"";
                if (client) {
                    if (g_client_bundle_id_fn) {
                        CFStringRef bid = g_client_bundle_id_fn(client);
                        if (bid) bundleId = [(__bridge NSString *)bid copy];
                    }
                    if (g_client_display_name_fn) {
                        CFStringRef dn = g_client_display_name_fn(client);
                        if (dn) appName = [(__bridge NSString *)dn copy];
                    }
                }
                finishWith(isPlaying, bundleId, appName);
            });
        };

        if (g_get_playing_fn) {
            g_get_playing_fn(g_work_queue, ^(Boolean isPlaying) {
                fetchClient(isPlaying ? YES : NO);
            });
        } else {
            fetchClient(NO);
        }
    });
}

static void schedule_refresh(BOOL forceArtwork) {
    dispatch_async(g_work_queue, ^{
        if (forceArtwork) {
            g_refresh_scheduled = NO;
            fetch_and_emit_state(YES);
            return;
        }
        if (g_refresh_scheduled) {
            return;
        }
        g_refresh_scheduled = YES;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(30 * NSEC_PER_MSEC)), g_work_queue, ^{
            g_refresh_scheduled = NO;
            fetch_and_emit_state(NO);
        });
    });
}

static void *stdin_command_thread(void *arg) {
    (void)arg;
    char line[512];
    while (fgets(line, sizeof(line), stdin) != NULL) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0) {
            continue;
        }
        if (strcmp(line, "CMD:PLAY_PAUSE") == 0) {
            if (g_send_cmd_fn) g_send_cmd_fn(2, NULL);
        } else if (strcmp(line, "CMD:PLAY") == 0) {
            if (g_send_cmd_fn) g_send_cmd_fn(0, NULL);
        } else if (strcmp(line, "CMD:PAUSE") == 0) {
            if (g_send_cmd_fn) g_send_cmd_fn(1, NULL);
        } else if (strcmp(line, "CMD:NEXT") == 0) {
            if (g_send_cmd_fn) g_send_cmd_fn(4, NULL);
        } else if (strcmp(line, "CMD:PREV") == 0) {
            if (g_send_cmd_fn) g_send_cmd_fn(5, NULL);
        } else if (strncmp(line, "CMD:SEEK:", 9) == 0) {
            double sec = strtod(line + 9, NULL);
            if (!isfinite(sec) || sec < 0.0) {
                sec = 0.0;
            }
            if (g_set_elapsed_fn) {
                g_set_elapsed_fn(sec);
                schedule_refresh(NO);
            }
        } else if (strcmp(line, "CMD:PING") == 0) {
            schedule_refresh(YES);
        } else if (strcmp(line, "CMD:QUIT") == 0) {
            _exit(0);
        }
    }
    // Parent closed stdin pipe -> exit cleanly so no orphan process remains.
    _exit(0);
    return NULL;
}

static NSString *resolve_mr_notification(const char *symbolName, NSString *fallback) {
    if (g_mr_handle) {
        CFStringRef *sym = (CFStringRef *)dlsym(g_mr_handle, symbolName);
        if (sym && *sym) {
            return (__bridge NSString *)(*sym);
        }
    }
    return fallback;
}

// Entry point invoked from /usr/bin/perl via DynaLoader::dl_install_xsub.
// Never returns; exits cleanly on stdin EOF or parent death.
__attribute__((visibility("default")))
void dm_mr_perl_run(void *my_perl, void *cv) {
    (void)my_perl;
    (void)cv;

    @autoreleasepool {
        setvbuf(stdout, NULL, _IOLBF, 0);

        g_mr_handle = dlopen("/System/Library/PrivateFrameworks/MediaRemote.framework/MediaRemote", RTLD_LAZY);
        if (!g_mr_handle) {
            emit_json_line(@{@"error": @"dlopen_failed"});
            _exit(1);
        }

        g_register_fn = (MRRegisterFn)dlsym(g_mr_handle, "MRMediaRemoteRegisterForNowPlayingNotifications");
        g_get_info_fn = (MRGetNowPlayingInfoFn)dlsym(g_mr_handle, "MRMediaRemoteGetNowPlayingInfo");
        g_get_playing_fn = (MRGetIsPlayingFn)dlsym(g_mr_handle, "MRMediaRemoteGetNowPlayingApplicationIsPlaying");
        g_get_client_fn = (MRGetNowPlayingClientFn)dlsym(g_mr_handle, "MRMediaRemoteGetNowPlayingClient");
        g_client_bundle_id_fn = (MRClientGetStrFn)dlsym(g_mr_handle, "MRNowPlayingClientGetBundleIdentifier");
        g_client_display_name_fn = (MRClientGetStrFn)dlsym(g_mr_handle, "MRNowPlayingClientGetDisplayName");
        g_send_cmd_fn = (MRSendCommandFn)dlsym(g_mr_handle, "MRMediaRemoteSendCommand");
        g_set_elapsed_fn = (MRSetElapsedTimeFn)dlsym(g_mr_handle, "MRMediaRemoteSetElapsedTime");

        if (!g_get_info_fn) {
            emit_json_line(@{@"error": @"missing_symbols"});
            _exit(1);
        }

        g_work_queue = dispatch_queue_create("com.deskmate.mediaremote.adapter", DISPATCH_QUEUE_SERIAL);

        if (g_register_fn) {
            g_register_fn(g_work_queue);
        }

        NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
        NSArray<NSString *> *names = @[
            resolve_mr_notification("kMRMediaRemoteNowPlayingInfoDidChangeNotification",
                                    @"kMRMediaRemoteNowPlayingInfoDidChangeNotification"),
            resolve_mr_notification("kMRMediaRemoteNowPlayingApplicationIsPlayingDidChangeNotification",
                                    @"kMRMediaRemoteNowPlayingApplicationIsPlayingDidChangeNotification"),
            resolve_mr_notification("kMRMediaRemoteNowPlayingApplicationDidChangeNotification",
                                    @"kMRMediaRemoteNowPlayingApplicationDidChangeNotification"),
            resolve_mr_notification("kMRMediaRemoteNowPlayingPlaybackQueueDidChangeNotification",
                                    @"kMRMediaRemoteNowPlayingPlaybackQueueDidChangeNotification"),
        ];

        for (NSString *name in names) {
            [nc addObserverForName:name
                            object:nil
                             queue:nil
                        usingBlock:^(__unused NSNotification *note) {
                schedule_refresh(NO);
            }];
        }

        pthread_t tid;
        if (pthread_create(&tid, NULL, stdin_command_thread, NULL) == 0) {
            pthread_detach(tid);
        }

        // Emit initial snapshot immediately.
        schedule_refresh(YES);

        // Run main RunLoop to keep process alive and deliver notifications.
        CFRunLoopRun();
    }
    _exit(0);
}
