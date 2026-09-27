#include "fractal_navigation.h"

void dragPan(clFractal& cf, fractalNavigationParameters& nav, ImGuiIO& io)
{
	nav.draggingCenter = true;
	nav.dragOffset.x = ImGui::GetMouseDragDelta(0).x;
	nav.dragOffset.y = ImGui::GetMouseDragDelta(0).y;
}

void dragZoom(clFractal& cf, fractalNavigationParameters& nav, ImGuiIO& io)
{
	nav.draggingZoom = true;
	nav.dragOffset.x = ImGui::GetMouseDragDelta(0).x;
	nav.dragOffset.y = ImGui::GetMouseDragDelta(0).y;
	nav.dragZoomFactor = std::exp(-(float)ImGui::GetMouseDragDelta(0).y / 100.f);
	nav.dragStart.x = (int)((io.MousePos.x - nav.coursorPos.x - nav.dragOffset.x));
	nav.dragStart.y = (int)((io.MousePos.y - nav.coursorPos.y - nav.dragOffset.y));
}

void dragRotate(clFractal& cf, fractalNavigationParameters& nav, ImGuiIO& io)
{
	nav.draggingRotate = true;
	nav.mouseStartToCenterX = nav.dragStart.x - cf.image.size.x / 2.f;
	nav.mouseStartToCenterY = nav.dragStart.y - cf.image.size.y / 2.f;
	nav.mouseToCenterX = nav.dragStart.x + ImGui::GetMouseDragDelta(0).x - cf.image.size.x / 2.f;
	nav.mouseToCenterY = nav.dragStart.y + ImGui::GetMouseDragDelta(0).y - cf.image.size.y / 2.f;
	nav.startAngle = -atan2(nav.mouseStartToCenterY, nav.mouseStartToCenterX);
	nav.dragAngle = atan2(nav.mouseToCenterY, nav.mouseToCenterX) + nav.startAngle;
	nav.dragRotation = Complex<double>(cos(nav.dragAngle), sin(nav.dragAngle));
}

cl_double2 imgCoordinateCenterAfterZoom(clFractal& cf, fractalNavigationParameters& nav)
{
	const cl_double2 ret = {
		nav.dragStart.x - (nav.dragStart.x - (double)cf.image.size.x / 2.) / nav.dragZoomFactor,
		nav.dragStart.y - (nav.dragStart.y - (double)cf.image.size.y / 2.) / nav.dragZoomFactor
	};
	return ret;
}

Complex<double> get_complex_offset(const int dx, const int dy, const clFractal& cf)
{
	const double dxDouble = (double)dx * cf.image.zoom;
	const double dyDouble = (double)dy * cf.image.zoom;
	const double xRange = cf.image.span.x / cf.image.zoom;
	const double yRange = cf.image.span.y / cf.image.zoom;
	double xOffset = -dxDouble / cf.image.size.x * xRange;
	double yOffset = dyDouble / cf.image.size.y * yRange;
	return Complex<double>(xOffset, yOffset) * cf.image.rotation();
}