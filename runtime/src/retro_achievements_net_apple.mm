// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
#include "retro_achievements_net.h"

#import <Foundation/Foundation.h>

@interface NebulaRetroNoRedirect : NSObject <NSURLSessionTaskDelegate>
@end
@implementation NebulaRetroNoRedirect
- (void)URLSession:(NSURLSession*)session
                          task:(NSURLSessionTask*)task
    willPerformHTTPRedirection:(NSHTTPURLResponse*)response
                    newRequest:(NSURLRequest*)request
             completionHandler:(void (^)(NSURLRequest*))completion {
    (void)session;
    (void)task;
    (void)response;
    (void)request;
    completion(nil);
}
@end

namespace galaxy::retro {

int https_post(const std::string& url, const std::string& body, const std::string& content_type,
               const std::string& user_agent, std::string& answer) {
    answer.clear();
    if (url.rfind(kSite, 0) != 0) return 0;
    @autoreleasepool {
        NSURL* address = [NSURL URLWithString:[NSString stringWithUTF8String:url.c_str()]];
        if (address == nil) return 0;
        NSURLSessionConfiguration* configuration = [NSURLSessionConfiguration ephemeralSessionConfiguration];
        configuration.timeoutIntervalForRequest = 15.0;
        configuration.timeoutIntervalForResource = 30.0;
        configuration.HTTPShouldSetCookies = NO;
        configuration.HTTPAdditionalHeaders = @{@"User-Agent" : [NSString stringWithUTF8String:user_agent.c_str()]};
        NSURLSession* session = [NSURLSession sessionWithConfiguration:configuration
                                                              delegate:[[NebulaRetroNoRedirect alloc] init]
                                                         delegateQueue:nil];
        NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:address];
        request.HTTPMethod = @"POST";
        request.HTTPBody = [NSData dataWithBytes:body.data() length:body.size()];
        [request setValue:[NSString stringWithUTF8String:content_type.c_str()] forHTTPHeaderField:@"Content-Type"];
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        __block int status = 0;
        __block std::string got;
        NSURLSessionDataTask* task = [session
            dataTaskWithRequest:request
              completionHandler:^(NSData* data, NSURLResponse* response, NSError* error) {
                  if (error == nil && [response isKindOfClass:[NSHTTPURLResponse class]] && data.length <= kAnswerMost) {
                      status = static_cast<int>(((NSHTTPURLResponse*)response).statusCode);
                      got.assign(static_cast<const char*>(data.bytes), data.length);
                  }
                  dispatch_semaphore_signal(done);
              }];
        [task resume];
        dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
        [session finishTasksAndInvalidate];
        answer = got;
        return status;
    }
}

}  // namespace galaxy::retro
