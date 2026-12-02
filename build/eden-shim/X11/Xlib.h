// A stand-in: Vulkan's header asks for X11's types where no other window system is named. None is used here.
#pragma once
typedef struct _XDisplay Display;
typedef unsigned long Window;
typedef unsigned long VisualID;
