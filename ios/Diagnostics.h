#pragma once
@class UIView, UIViewController;
void daisy_logs_start(void);
double daisy_logs_time(void);    // seconds since the log began, as its lines give them
void daisy_logs_share(UIView *button, UIViewController *presenter);
