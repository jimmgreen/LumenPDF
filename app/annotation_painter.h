#pragma once
#include "core/document.h"
#include <lg/Core.h>
#include <functional>
namespace lpdf {
void DrawAnnotationPreview(lg::Painter&,const Annotation&,float scale,
                           const std::function<lg::Point(Point)>& toScreen);
}
