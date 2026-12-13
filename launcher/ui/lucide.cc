// Copyright 2026 Elixir Project Authors
// Licensed under the Apache License, Version 2.0
#include "ui/lucide.h"

#include <wrl/client.h>

#include <charconv>
#include <cmath>
#include <utility>
#include <vector>

#include "ui/ui.h"

namespace elixir::launcher::ui::lucide {
namespace {

using Microsoft::WRL::ComPtr;

struct Entry {
  wchar_t glyph;
  std::string_view name;
  std::string_view svg;
};

constexpr Entry kPhosphorIcons[] = {
    {glyph::kHome, "house",
     R"(M219.31,108.68l-80-80a16,16,0,0,0-22.62,0l-80,80A15.87,15.87,0,0,0,32,120v96a8,8,0,0,0,8,8h64a8,8,0,0,0,8-8V160h32v56a8,8,0,0,0,8,8h64a8,8,0,0,0,8-8V120A15.87,15.87,0,0,0,219.31,108.68ZM208,208H160V152a8,8,0,0,0-8-8H104a8,8,0,0,0-8,8v56H48V120l80-80,80,80Z)"},
    {glyph::kPackage, "package",
     R"(M223.68,66.15,135.68,18a15.88,15.88,0,0,0-15.36,0l-88,48.17a16,16,0,0,0-8.32,14v95.64a16,16,0,0,0,8.32,14l88,48.17a15.88,15.88,0,0,0,15.36,0l88-48.17a16,16,0,0,0,8.32-14V80.18A16,16,0,0,0,223.68,66.15ZM128,32l80.34,44-29.77,16.3-80.35-44ZM128,120,47.66,76l33.9-18.56,80.34,44ZM40,90l80,43.78v85.79L40,175.82Zm176,85.78h0l-80,43.79V133.82l32-17.51V152a8,8,0,0,0,16,0V107.55L216,90v85.77Z)"},
    {glyph::kSettings, "gear",
     R"(M128,80a48,48,0,1,0,48,48A48.05,48.05,0,0,0,128,80Zm0,80a32,32,0,1,1,32-32A32,32,0,0,1,128,160Zm88-29.84q.06-2.16,0-4.32l14.92-18.64a8,8,0,0,0,1.48-7.06,107.21,107.21,0,0,0-10.88-26.25,8,8,0,0,0-6-3.93l-23.72-2.64q-1.48-1.56-3-3L186,40.54a8,8,0,0,0-3.94-6,107.71,107.71,0,0,0-26.25-10.87,8,8,0,0,0-7.06,1.49L130.16,40Q128,40,125.84,40L107.2,25.11a8,8,0,0,0-7.06-1.48A107.6,107.6,0,0,0,73.89,34.51a8,8,0,0,0-3.93,6L67.32,64.27q-1.56,1.49-3,3L40.54,70a8,8,0,0,0-6,3.94,107.71,107.71,0,0,0-10.87,26.25,8,8,0,0,0,1.49,7.06L40,125.84Q40,128,40,130.16L25.11,148.8a8,8,0,0,0-1.48,7.06,107.21,107.21,0,0,0,10.88,26.25,8,8,0,0,0,6,3.93l23.72,2.64q1.49,1.56,3,3L70,215.46a8,8,0,0,0,3.94,6,107.71,107.71,0,0,0,26.25,10.87,8,8,0,0,0,7.06-1.49L125.84,216q2.16.06,4.32,0l18.64,14.92a8,8,0,0,0,7.06,1.48,107.21,107.21,0,0,0,26.25-10.88,8,8,0,0,0,3.93-6l2.64-23.72q1.56-1.48,3-3L215.46,186a8,8,0,0,0,6-3.94,107.71,107.71,0,0,0,10.87-26.25,8,8,0,0,0-1.49-7.06Zm-16.1-6.5a73.93,73.93,0,0,1,0,8.68,8,8,0,0,0,1.74,5.48l14.19,17.73a91.57,91.57,0,0,1-6.23,15L187,173.11a8,8,0,0,0-5.1,2.64,74.11,74.11,0,0,1-6.14,6.14,8,8,0,0,0-2.64,5.1l-2.51,22.58a91.32,91.32,0,0,1-15,6.23l-17.74-14.19a8,8,0,0,0-5-1.75h-.48a73.93,73.93,0,0,1-8.68,0,8,8,0,0,0-5.48,1.74L100.45,215.8a91.57,91.57,0,0,1-15-6.23L82.89,187a8,8,0,0,0-2.64-5.1,74.11,74.11,0,0,1-6.14-6.14,8,8,0,0,0-5.1-2.64L46.43,170.6a91.32,91.32,0,0,1-6.23-15l14.19-17.74a8,8,0,0,0,1.74-5.48,73.93,73.93,0,0,1,0-8.68,8,8,0,0,0-1.74-5.48L40.2,100.45a91.57,91.57,0,0,1,6.23-15L69,82.89a8,8,0,0,0,5.1-2.64,74.11,74.11,0,0,1,6.14-6.14A8,8,0,0,0,82.89,69L85.4,46.43a91.32,91.32,0,0,1,15-6.23l17.74,14.19a8,8,0,0,0,5.48,1.74,73.93,73.93,0,0,1,8.68,0,8,8,0,0,0,5.48-1.74L155.55,40.2a91.57,91.57,0,0,1,15,6.23L173.11,69a8,8,0,0,0,2.64,5.1,74.11,74.11,0,0,1,6.14,6.14,8,8,0,0,0,5.1,2.64l22.58,2.51a91.32,91.32,0,0,1,6.23,15l-14.19,17.74A8,8,0,0,0,199.87,123.66Z)"},
    {glyph::kDiagnostic, "pulse",
     R"(M240,128a8,8,0,0,1-8,8H204.94l-37.78,75.58A8,8,0,0,1,160,216h-.4a8,8,0,0,1-7.08-5.14L95.35,60.76,63.28,131.31A8,8,0,0,1,56,136H24a8,8,0,0,1,0-16H50.85L88.72,36.69a8,8,0,0,1,14.76.46l57.51,151,31.85-63.71A8,8,0,0,1,200,120h32A8,8,0,0,1,240,128Z)"},
    {glyph::kBug, "bug",
     R"(M144,92a12,12,0,1,1,12,12A12,12,0,0,1,144,92ZM100,80a12,12,0,1,0,12,12A12,12,0,0,0,100,80Zm116,64A87.76,87.76,0,0,1,213,167l22.24,9.72A8,8,0,0,1,232,192a7.89,7.89,0,0,1-3.2-.67L207.38,182a88,88,0,0,1-158.76,0L27.2,191.33A7.89,7.89,0,0,1,24,192a8,8,0,0,1-3.2-15.33L43,167A87.76,87.76,0,0,1,40,144v-8H16a8,8,0,0,1,0-16H40v-8a87.76,87.76,0,0,1,3-23L20.8,79.33a8,8,0,1,1,6.4-14.66L48.62,74a88,88,0,0,1,158.76,0l21.42-9.36a8,8,0,0,1,6.4,14.66L213,89.05a87.76,87.76,0,0,1,3,23v8h24a8,8,0,0,1,0,16H216ZM56,120H200v-8a72,72,0,0,0-144,0Zm64,95.54V136H56v8A72.08,72.08,0,0,0,120,215.54ZM200,144v-8H136v79.54A72.08,72.08,0,0,0,200,144Z)"},
    {glyph::kSync, "arrows-clockwise",
     R"(M224,48V96a8,8,0,0,1-8,8H168a8,8,0,0,1,0-16h28.69L182.06,73.37a79.56,79.56,0,0,0-56.13-23.43h-.45A79.52,79.52,0,0,0,69.59,72.71,8,8,0,0,1,58.41,61.27a96,96,0,0,1,135,.79L208,76.69V48a8,8,0,0,1,16,0ZM186.41,183.29a80,80,0,0,1-112.47-.66L59.31,168H88a8,8,0,0,0,0-16H40a8,8,0,0,0-8,8v48a8,8,0,0,0,16,0V179.31l14.63,14.63A95.43,95.43,0,0,0,130,222.06h.53a95.36,95.36,0,0,0,67.07-27.33,8,8,0,0,0-11.18-11.44Z)"},
    {glyph::kRefresh, "arrow-clockwise",
     R"(M240,56v48a8,8,0,0,1-8,8H184a8,8,0,0,1,0-16H211.4L184.81,71.64l-.25-.24a80,80,0,1,0-1.67,114.78,8,8,0,0,1,11,11.63A95.44,95.44,0,0,1,128,224h-1.32A96,96,0,1,1,195.75,60L224,85.8V56a8,8,0,1,1,16,0Z)"},
    {glyph::kReset, "arrow-counter-clockwise",
     R"(M224,128a96,96,0,0,1-94.71,96H128A95.38,95.38,0,0,1,62.1,197.8a8,8,0,0,1,11-11.63A80,80,0,1,0,71.43,71.39a3.07,3.07,0,0,1-.26.25L44.59,96H72a8,8,0,0,1,0,16H24a8,8,0,0,1-8-8V56a8,8,0,0,1,16,0V85.8L60.25,60A96,96,0,0,1,224,128Z)"},
    {glyph::kInfo, "info",
     R"(M128,24A104,104,0,1,0,232,128,104.11,104.11,0,0,0,128,24Zm0,192a88,88,0,1,1,88-88A88.1,88.1,0,0,1,128,216Zm16-40a8,8,0,0,1-8,8,16,16,0,0,1-16-16V128a8,8,0,0,1,0-16,16,16,0,0,1,16,16v40A8,8,0,0,1,144,176ZM112,84a12,12,0,1,1,12,12A12,12,0,0,1,112,84Z)"},
    {glyph::kPlay, "play",
     R"(M232.4,114.49,88.32,26.35a16,16,0,0,0-16.2-.3A15.86,15.86,0,0,0,64,39.87V216.13A15.94,15.94,0,0,0,80,232a16.07,16.07,0,0,0,8.36-2.35L232.4,141.51a15.81,15.81,0,0,0,0-27ZM80,215.94V40l143.83,88Z)"},
    {glyph::kFolder, "folder-open",
     R"(M245,110.64A16,16,0,0,0,232,104H216V88a16,16,0,0,0-16-16H130.67L102.94,51.2a16.14,16.14,0,0,0-9.6-3.2H40A16,16,0,0,0,24,64V208h0a8,8,0,0,0,8,8H211.1a8,8,0,0,0,7.59-5.47l28.49-85.47A16.05,16.05,0,0,0,245,110.64ZM93.34,64,123.2,86.4A8,8,0,0,0,128,88h72v16H69.77a16,16,0,0,0-15.18,10.94L40,158.7V64Zm112,136H43.1l26.67-80H232Z)"},
    {glyph::kCopy, "copy",
     R"(M216,32H88a8,8,0,0,0-8,8V80H40a8,8,0,0,0-8,8V216a8,8,0,0,0,8,8H168a8,8,0,0,0,8-8V176h40a8,8,0,0,0,8-8V40A8,8,0,0,0,216,32ZM160,208H48V96H160Zm48-48H176V88a8,8,0,0,0-8-8H96V48H208Z)"},
    {glyph::kSave, "floppy-disk",
     R"(M219.31,72,184,36.69A15.86,15.86,0,0,0,172.69,32H48A16,16,0,0,0,32,48V208a16,16,0,0,0,16,16H208a16,16,0,0,0,16-16V83.31A15.86,15.86,0,0,0,219.31,72ZM168,208H88V152h80Zm40,0H184V152a16,16,0,0,0-16-16H88a16,16,0,0,0-16,16v56H48V48H172.69L208,83.31ZM160,72a8,8,0,0,1-8,8H96a8,8,0,0,1,0-16h56A8,8,0,0,1,160,72Z)"},
    {glyph::kDelete, "trash",
     R"(M216,48H176V40a24,24,0,0,0-24-24H104A24,24,0,0,0,80,40v8H40a8,8,0,0,0,0,16h8V208a16,16,0,0,0,16,16H192a16,16,0,0,0,16-16V64h8a8,8,0,0,0,0-16ZM96,40a8,8,0,0,1,8-8h48a8,8,0,0,1,8,8v8H96Zm96,168H64V64H192ZM112,104v64a8,8,0,0,1-16,0V104a8,8,0,0,1,16,0Zm48,0v64a8,8,0,0,1-16,0V104a8,8,0,0,1,16,0Z)"},
    {glyph::kCheck, "check",
     R"(M229.66,77.66l-128,128a8,8,0,0,1-11.32,0l-56-56a8,8,0,0,1,11.32-11.32L96,188.69,218.34,66.34a8,8,0,0,1,11.32,11.32Z)"},
    {glyph::kCancel, "x",
     R"(M205.66,194.34a8,8,0,0,1-11.32,11.32L128,139.31,61.66,205.66a8,8,0,0,1-11.32-11.32L116.69,128,50.34,61.66A8,8,0,0,1,61.66,50.34L128,116.69l66.34-66.35a8,8,0,0,1,11.32,11.32L139.31,128Z)"},
    {glyph::kWarning, "warning",
     R"(M236.8,188.09,149.35,36.22h0a24.76,24.76,0,0,0-42.7,0L19.2,188.09a23.51,23.51,0,0,0,0,23.72A24.35,24.35,0,0,0,40.55,224h174.9a24.35,24.35,0,0,0,21.33-12.19A23.51,23.51,0,0,0,236.8,188.09ZM222.93,203.8a8.5,8.5,0,0,1-7.48,4.2H40.55a8.5,8.5,0,0,1-7.48-4.2,7.59,7.59,0,0,1,0-7.72L120.52,44.21a8.75,8.75,0,0,1,15,0l87.45,151.87A7.59,7.59,0,0,1,222.93,203.8ZM120,144V104a8,8,0,0,1,16,0v40a8,8,0,0,1-16,0Zm20,36a12,12,0,1,1-12-12A12,12,0,0,1,140,180Z)"},
    {glyph::kOpenFile, "file",
     R"(M213.66,82.34l-56-56A8,8,0,0,0,152,24H56A16,16,0,0,0,40,40V216a16,16,0,0,0,16,16H200a16,16,0,0,0,16-16V88A8,8,0,0,0,213.66,82.34ZM160,51.31,188.69,80H160ZM200,216H56V40h88V88a8,8,0,0,0,8,8h48V216Z)"},
    {glyph::kOpenExternal, "arrow-square-out",
     R"(M224,104a8,8,0,0,1-16,0V59.32l-66.33,66.34a8,8,0,0,1-11.32-11.32L196.68,48H152a8,8,0,0,1,0-16h64a8,8,0,0,1,8,8Zm-40,24a8,8,0,0,0-8,8v72H48V80h72a8,8,0,0,0,0-16H48A16,16,0,0,0,32,80V208a16,16,0,0,0,16,16H176a16,16,0,0,0,16-16V136A8,8,0,0,0,184,128Z)"},
    {glyph::kShield, "shield-check",
     R"(M208,40H48A16,16,0,0,0,32,56v56c0,52.72,25.52,84.67,46.93,102.19,23.06,18.86,46,25.26,47,25.53a8,8,0,0,0,4.2,0c1-.27,23.91-6.67,47-25.53C198.48,196.67,224,164.72,224,112V56A16,16,0,0,0,208,40Zm0,72c0,37.07-13.66,67.16-40.6,89.42A129.3,129.3,0,0,1,128,223.62a128.25,128.25,0,0,1-38.92-21.81C61.82,179.51,48,149.3,48,112l0-56,160,0ZM82.34,141.66a8,8,0,0,1,11.32-11.32L112,148.69l50.34-50.35a8,8,0,0,1,11.32,11.32l-56,56a8,8,0,0,1-11.32,0Z)"},
    {glyph::kDownload, "download",
     R"(M240,136v64a16,16,0,0,1-16,16H32a16,16,0,0,1-16-16V136a16,16,0,0,1,16-16H72a8,8,0,0,1,0,16H32v64H224V136H184a8,8,0,0,1,0-16h40A16,16,0,0,1,240,136Zm-117.66-2.34a8,8,0,0,0,11.32,0l48-48a8,8,0,0,0-11.32-11.32L136,108.69V24a8,8,0,0,0-16,0v84.69L85.66,74.34A8,8,0,0,0,74.34,85.66ZM200,168a12,12,0,1,0-12,12A12,12,0,0,0,200,168Z)"},
    {glyph::kDocument, "file-text",
     R"(M213.66,82.34l-56-56A8,8,0,0,0,152,24H56A16,16,0,0,0,40,40V216a16,16,0,0,0,16,16H200a16,16,0,0,0,16-16V88A8,8,0,0,0,213.66,82.34ZM160,51.31,188.69,80H160ZM200,216H56V40h88V88a8,8,0,0,0,8,8h48V216Zm-32-80a8,8,0,0,1-8,8H96a8,8,0,0,1,0-16h64A8,8,0,0,1,168,136Zm0,32a8,8,0,0,1-8,8H96a8,8,0,0,1,0-16h64A8,8,0,0,1,168,168Z)"},
    {glyph::kAdd, "plus",
     R"(M224,128a8,8,0,0,1-8,8H136v80a8,8,0,0,1-16,0V136H40a8,8,0,0,1,0-16h80V40a8,8,0,0,1,16,0v80h80A8,8,0,0,1,224,128Z)"},
    {glyph::kChevronRight, "caret-right",
     R"(M181.66,133.66l-80,80a8,8,0,0,1-11.32-11.32L164.69,128,90.34,53.66a8,8,0,0,1,11.32-11.32l80,80A8,8,0,0,1,181.66,133.66Z)"},
    {glyph::kChevronDown, "caret-down",
     R"(M213.66,101.66l-80,80a8,8,0,0,1-11.32,0l-80-80A8,8,0,0,1,53.66,90.34L128,164.69l74.34-74.35a8,8,0,0,1,11.32,11.32Z)"},
    {glyph::kStop, "stop",
     R"(M200,40H56A16,16,0,0,0,40,56V200a16,16,0,0,0,16,16H200a16,16,0,0,0,16-16V56A16,16,0,0,0,200,40Zm0,160H56V56H200V200Z)"},
    {glyph::kFlag, "flag",
     R"(M42.76,50A8,8,0,0,0,40,56V224a8,8,0,0,0,16,0V179.77c26.79-21.16,49.87-9.75,76.45,3.41,16.4,8.11,34.06,16.85,53,16.85,13.93,0,28.54-4.75,43.82-18a8,8,0,0,0,2.76-6V56A8,8,0,0,0,218.76,50c-28,24.23-51.72,12.49-79.21-1.12C111.07,34.76,78.78,18.79,42.76,50ZM216,172.25c-26.79,21.16-49.87,9.74-76.45-3.41-25-12.35-52.81-26.13-83.55-8.4V59.79c26.79-21.16,49.87-9.75,76.45,3.4,25,12.35,52.82,26.13,83.55,8.4Z)"},
    {glyph::kGame, "game-controller",
     R"(M176,112H152a8,8,0,0,1,0-16h24a8,8,0,0,1,0,16ZM104,96H96V88a8,8,0,0,0-16,0v8H72a8,8,0,0,0,0,16h8v8a8,8,0,0,0,16,0v-8h8a8,8,0,0,0,0-16ZM241.48,200.65a36,36,0,0,1-54.94,4.81c-.12-.12-.24-.24-.35-.37L146.48,160h-37L69.81,205.09l-.35.37A36.08,36.08,0,0,1,44,216,36,36,0,0,1,8.56,173.75a.68.68,0,0,1,0-.14L24.93,89.52A59.88,59.88,0,0,1,83.89,40H172a60.08,60.08,0,0,1,59,49.25c0,.06,0,.12,0,.18l16.37,84.17a.68.68,0,0,1,0,.14A35.74,35.74,0,0,1,241.48,200.65ZM172,144a44,44,0,0,0,0-88H83.89A43.9,43.9,0,0,0,40.68,92.37l0,.13L24.3,176.59A20,20,0,0,0,58,194.3l41.92-47.59a8,8,0,0,1,6-2.71Zm59.7,32.59-8.74-45A60,60,0,0,1,172,160h-4.2L198,194.31a20.09,20.09,0,0,0,17.46,5.39,20,20,0,0,0,16.23-23.11Z)"},
    {glyph::kLink, "link",
     R"(M240,88.23a54.43,54.43,0,0,1-16,37L189.25,160a54.27,54.27,0,0,1-38.63,16h-.05A54.63,54.63,0,0,1,96,119.84a8,8,0,0,1,16,.45A38.62,38.62,0,0,0,150.58,160h0a38.39,38.39,0,0,0,27.31-11.31l34.75-34.75a38.63,38.63,0,0,0-54.63-54.63l-11,11A8,8,0,0,1,135.7,59l11-11A54.65,54.65,0,0,1,224,48,54.86,54.86,0,0,1,240,88.23ZM109,185.66l-11,11A38.41,38.41,0,0,1,70.6,208h0a38.63,38.63,0,0,1-27.29-65.94L78,107.31A38.63,38.63,0,0,1,144,135.71a8,8,0,0,0,16,.45A54.86,54.86,0,0,0,144,96a54.65,54.65,0,0,0-77.27,0L32,130.75A54.62,54.62,0,0,0,70.56,224h0a54.28,54.28,0,0,0,38.64-16l11-11A8,8,0,0,0,109,185.66Z)"},
    {glyph::kUndo, "arrow-u-up-left",
     R"(M232,144a64.07,64.07,0,0,1-64,64H80a8,8,0,0,1,0-16h88a48,48,0,0,0,0-96H51.31l34.35,34.34a8,8,0,0,1-11.32,11.32l-48-48a8,8,0,0,1,0-11.32l48-48A8,8,0,0,1,85.66,45.66L51.31,80H168A64.07,64.07,0,0,1,232,144Z)"},
    {glyph::kRedo, "arrow-u-up-right",
     R"(M170.34,130.34,204.69,96H88a48,48,0,0,0,0,96h88a8,8,0,0,1,0,16H88A64,64,0,0,1,88,80H204.69L170.34,45.66a8,8,0,0,1,11.32-11.32l48,48a8,8,0,0,1,0,11.32l-48,48a8,8,0,0,1-11.32-11.32Z)"},
    {glyph::kImport, "file-arrow-down",
     R"(M213.66,82.34l-56-56A8,8,0,0,0,152,24H56A16,16,0,0,0,40,40V216a16,16,0,0,0,16,16H200a16,16,0,0,0,16-16V88A8,8,0,0,0,213.66,82.34ZM160,51.31,188.69,80H160ZM200,216H56V40h88V88a8,8,0,0,0,8,8h48V216Zm-42.34-61.66a8,8,0,0,1,0,11.32l-24,24a8,8,0,0,1-11.32,0l-24-24a8,8,0,0,1,11.32-11.32L120,164.69V120a8,8,0,0,1,16,0v44.69l10.34-10.35A8,8,0,0,1,157.66,154.34Z)"},
    {glyph::kExport, "file-arrow-up",
     R"(M213.66,82.34l-56-56A8,8,0,0,0,152,24H56A16,16,0,0,0,40,40V216a16,16,0,0,0,16,16H200a16,16,0,0,0,16-16V88A8,8,0,0,0,213.66,82.34ZM160,51.31,188.69,80H160ZM200,216H56V40h88V88a8,8,0,0,0,8,8h48V216Zm-42.34-77.66a8,8,0,0,1-11.32,11.32L136,139.31V184a8,8,0,0,1-16,0V139.31l-10.34,10.35a8,8,0,0,1-11.32-11.32l24-24a8,8,0,0,1,11.32,0Z)"},
    {glyph::kBroom, "broom",
     R"(M235.5,216.81c-22.56-11-35.5-34.58-35.5-64.8V134.73a15.94,15.94,0,0,0-10.09-14.87L165,110a8,8,0,0,1-4.48-10.34l21.32-53a28,28,0,0,0-16.1-37,28.14,28.14,0,0,0-35.82,16,.61.61,0,0,0,0,.12L108.9,79a8,8,0,0,1-10.37,4.49L73.11,73.14A15.89,15.89,0,0,0,55.74,76.8C34.68,98.45,24,123.75,24,152a111.45,111.45,0,0,0,31.18,77.53A8,8,0,0,0,61,232H232a8,8,0,0,0,3.5-15.19ZM67.14,88l25.41,10.3a24,24,0,0,0,31.23-13.45l21-53c2.56-6.11,9.47-9.27,15.43-7a12,12,0,0,1,6.88,15.92L145.69,93.76a24,24,0,0,0,13.43,31.14L184,134.73V152c0,.33,0,.66,0,1L55.77,101.71A108.84,108.84,0,0,1,67.14,88Zm48,128a87.53,87.53,0,0,1-24.34-42,8,8,0,0,0-15.49,4,105.16,105.16,0,0,0,18.36,38H64.44A95.54,95.54,0,0,1,40,152a85.9,85.9,0,0,1,7.73-36.29l137.8,55.12c3,18,10.56,33.48,21.89,45.16Z)"},
    {glyph::kGlobe, "globe",
     R"(M128,24h0A104,104,0,1,0,232,128,104.12,104.12,0,0,0,128,24Zm88,104a87.61,87.61,0,0,1-3.33,24H174.16a157.44,157.44,0,0,0,0-48h38.51A87.61,87.61,0,0,1,216,128ZM102,168H154a115.11,115.11,0,0,1-26,45A115.27,115.27,0,0,1,102,168Zm-3.9-16a140.84,140.84,0,0,1,0-48h59.88a140.84,140.84,0,0,1,0,48ZM40,128a87.61,87.61,0,0,1,3.33-24H81.84a157.44,157.44,0,0,0,0,48H43.33A87.61,87.61,0,0,1,40,128ZM154,88H102a115.11,115.11,0,0,1,26-45A115.27,115.27,0,0,1,154,88Zm52.33,0H170.71a135.28,135.28,0,0,0-22.3-45.6A88.29,88.29,0,0,1,206.37,88ZM107.59,42.4A135.28,135.28,0,0,0,85.29,88H49.63A88.29,88.29,0,0,1,107.59,42.4ZM49.63,168H85.29a135.28,135.28,0,0,0,22.3,45.6A88.29,88.29,0,0,1,49.63,168Zm98.78,45.6a135.28,135.28,0,0,0,22.3-45.6h35.66A88.29,88.29,0,0,1,148.41,213.6Z)"},
    {glyph::kSearch, "magnifying-glass",
     R"(M229.66,218.34l-50.07-50.06a88.11,88.11,0,1,0-11.31,11.31l50.06,50.07a8,8,0,0,0,11.32-11.32ZM40,112a72,72,0,1,1,72,72A72.08,72.08,0,0,1,40,112Z)"},
    {glyph::kBack, "arrow-left",
     R"(M224,128a8,8,0,0,1-8,8H59.31l58.35,58.34a8,8,0,0,1-11.32,11.32l-72-72a8,8,0,0,1,0-11.32l72-72a8,8,0,0,1,11.32,11.32L59.31,120H216A8,8,0,0,1,224,128Z)"},
    {glyph::kEdit, "pencil-simple",
     R"(M227.31,73.37,182.63,28.68a16,16,0,0,0-22.63,0L36.69,152A15.86,15.86,0,0,0,32,163.31V208a16,16,0,0,0,16,16H92.69A15.86,15.86,0,0,0,104,219.31L227.31,96a16,16,0,0,0,0-22.63ZM92.69,208H48V163.31l88-88L180.69,120ZM192,108.68,147.31,64l24-24L216,84.68Z)"},
    {glyph::kEye, "eye",
     R"(M247.31,124.76c-.35-.79-8.82-19.58-27.65-38.41C194.57,61.26,162.88,48,128,48S61.43,61.26,36.34,86.35C17.51,105.18,9,124,8.69,124.76a8,8,0,0,0,0,6.5c.35.79,8.82,19.57,27.65,38.4C61.43,194.74,93.12,208,128,208s66.57-13.26,91.66-38.34c18.83-18.83,27.3-37.61,27.65-38.4A8,8,0,0,0,247.31,124.76ZM128,192c-30.78,0-57.67-11.19-79.93-33.25A133.47,133.47,0,0,1,25,128,133.33,133.33,0,0,1,48.07,97.25C70.33,75.19,97.22,64,128,64s57.67,11.19,79.93,33.25A133.46,133.46,0,0,1,231.05,128C223.84,141.46,192.43,192,128,192Zm0-112a48,48,0,1,0,48,48A48.05,48.05,0,0,0,128,80Zm0,80a32,32,0,1,1,32-32A32,32,0,0,1,128,160Z)"},
    {glyph::kEyeOff, "eye-slash",
     R"(M53.92,34.62A8,8,0,1,0,42.08,45.38L61.32,66.55C25,88.84,9.38,123.2,8.69,124.76a8,8,0,0,0,0,6.5c.35.79,8.82,19.57,27.65,38.4C61.43,194.74,93.12,208,128,208a127.11,127.11,0,0,0,52.07-10.83l22,24.21a8,8,0,1,0,11.84-10.76Zm47.33,75.84,41.67,45.85a32,32,0,0,1-41.67-45.85ZM128,192c-30.78,0-57.67-11.19-79.93-33.25A133.16,133.16,0,0,1,25,128c4.69-8.79,19.66-33.39,47.35-49.38l18,19.75a48,48,0,0,0,63.66,70l14.73,16.2A112,112,0,0,1,128,192Zm6-95.43a8,8,0,0,1,3-15.72,48.16,48.16,0,0,1,38.77,42.64,8,8,0,0,1-7.22,8.71,6.39,6.39,0,0,1-.75,0,8,8,0,0,1-8-7.26A32.09,32.09,0,0,0,134,96.57Zm113.28,34.69c-.42.94-10.55,23.37-33.36,43.8a8,8,0,1,1-10.67-11.92A132.77,132.77,0,0,0,231.05,128a133.15,133.15,0,0,0-23.12-30.77C185.67,75.19,158.78,64,128,64a118.37,118.37,0,0,0-19.36,1.57A8,8,0,1,1,106,49.79,134,134,0,0,1,128,48c34.88,0,66.57,13.26,91.66,38.35,18.83,18.83,27.3,37.62,27.65,38.41A8,8,0,0,1,247.31,131.26Z)"},
    {glyph::kPaste, "clipboard-text",
     R"(M168,152a8,8,0,0,1-8,8H96a8,8,0,0,1,0-16h64A8,8,0,0,1,168,152Zm-8-40H96a8,8,0,0,0,0,16h64a8,8,0,0,0,0-16Zm56-64V216a16,16,0,0,1-16,16H56a16,16,0,0,1-16-16V48A16,16,0,0,1,56,32H92.26a47.92,47.92,0,0,1,71.48,0H200A16,16,0,0,1,216,48ZM96,64h64a32,32,0,0,0-64,0ZM200,48H173.25A47.93,47.93,0,0,1,176,64v8a8,8,0,0,1-8,8H88a8,8,0,0,1-8-8V64a47.93,47.93,0,0,1,2.75-16H56V216H200Z)"},
    {glyph::kMonitor, "monitor",
     R"(M208,40H48A24,24,0,0,0,24,64V176a24,24,0,0,0,24,24H208a24,24,0,0,0,24-24V64A24,24,0,0,0,208,40Zm8,136a8,8,0,0,1-8,8H48a8,8,0,0,1-8-8V64a8,8,0,0,1,8-8H208a8,8,0,0,1,8,8Zm-48,48a8,8,0,0,1-8,8H96a8,8,0,0,1,0-16h64A8,8,0,0,1,168,224Z)"},
    {glyph::kWrench, "wrench",
     R"(M226.76,69a8,8,0,0,0-12.84-2.88l-40.3,37.19-17.23-3.7-3.7-17.23,37.19-40.3A8,8,0,0,0,187,29.24,72,72,0,0,0,88,96,72.34,72.34,0,0,0,94,124.94L33.79,177c-.15.12-.29.26-.43.39a32,32,0,0,0,45.26,45.26c.13-.13.27-.28.39-.42L131.06,162A72,72,0,0,0,232,96,71.56,71.56,0,0,0,226.76,69ZM160,152a56.14,56.14,0,0,1-27.07-7,8,8,0,0,0-9.92,1.77L67.11,211.51a16,16,0,0,1-22.62-22.62L109.18,133a8,8,0,0,0,1.77-9.93,56,56,0,0,1,58.36-82.31l-31.2,33.81a8,8,0,0,0-1.94,7.1L141.83,108a8,8,0,0,0,6.14,6.14l26.35,5.66a8,8,0,0,0,7.1-1.94l33.81-31.2A56.06,56.06,0,0,1,160,152Z)"},
};

bool IsSeparator(char c) { return c == ' ' || c == ',' || c == '\t' || c == '\r' || c == '\n'; }

void SkipSeparators(std::string_view text, std::size_t* at) {
  while (*at < text.size() && IsSeparator(text[*at])) ++*at;
}

bool ReadNumber(std::string_view text, std::size_t* at, float* value) {
  SkipSeparators(text, at);
  std::size_t end = *at;
  if (end < text.size() && (text[end] == '-' || text[end] == '+')) ++end;
  bool digits = false;
  bool point = false;
  while (end < text.size()) {
    const char c = text[end];
    if (c >= '0' && c <= '9') {
      digits = true;
    } else if (c == '.' && !point) {
      point = true;
    } else {
      break;
    }
    ++end;
  }
  if (!digits) return false;
  if (end < text.size() && (text[end] == 'e' || text[end] == 'E')) {
    std::size_t exponent = end + 1;
    if (exponent < text.size() && (text[exponent] == '-' || text[exponent] == '+')) ++exponent;
    if (exponent < text.size() && text[exponent] >= '0' && text[exponent] <= '9') {
      end = exponent;
      while (end < text.size() && text[end] >= '0' && text[end] <= '9') ++end;
    }
  }
  std::size_t first = *at;
  if (text[first] == '+') ++first;
  const auto result = std::from_chars(text.data() + first, text.data() + end, *value);
  if (result.ec != std::errc()) return false;
  *at = end;
  return true;
}

bool ReadFlag(std::string_view text, std::size_t* at, bool* flag) {
  SkipSeparators(text, at);
  if (*at >= text.size() || (text[*at] != '0' && text[*at] != '1')) return false;
  *flag = text[*at] == '1';
  ++*at;
  return true;
}

class Figures {
 public:
  Figures(ID2D1GeometrySink* sink, float scale) : sink_(sink), scale_(scale) {}

  void MoveTo(D2D1_POINT_2F point) {
    End();
    sink_->BeginFigure(Scaled(point), D2D1_FIGURE_BEGIN_FILLED);
    open_ = true;
    start_ = current_ = point;
  }
  void LineTo(D2D1_POINT_2F point) {
    Begin();
    sink_->AddLine(Scaled(point));
    current_ = point;
  }
  void CubicTo(D2D1_POINT_2F first, D2D1_POINT_2F second, D2D1_POINT_2F point) {
    Begin();
    sink_->AddBezier(D2D1::BezierSegment(Scaled(first), Scaled(second), Scaled(point)));
    current_ = point;
  }
  void QuadraticTo(D2D1_POINT_2F control, D2D1_POINT_2F point) {
    Begin();
    sink_->AddQuadraticBezier(D2D1::QuadraticBezierSegment(Scaled(control), Scaled(point)));
    current_ = point;
  }
  void ArcTo(float rx, float ry, float rotation, bool large, bool sweep, D2D1_POINT_2F point) {
    if (rx == 0.0f || ry == 0.0f) {
      LineTo(point);
      return;
    }
    if (point.x == current_.x && point.y == current_.y) return;
    Begin();
    sink_->AddArc(D2D1::ArcSegment(Scaled(point), D2D1::SizeF(std::fabs(rx) * scale_, std::fabs(ry) * scale_), rotation,
                                   sweep ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
                                   large ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    current_ = point;
  }
  void Close() {
    if (!open_) return;
    sink_->EndFigure(D2D1_FIGURE_END_CLOSED);
    open_ = false;
    current_ = start_;
  }
  void End() {
    if (!open_) return;
    sink_->EndFigure(D2D1_FIGURE_END_OPEN);
    open_ = false;
  }
  D2D1_POINT_2F current() const { return current_; }

  void StartElement() {
    End();
    start_ = current_ = D2D1::Point2F(0.0f, 0.0f);
  }

 private:
  D2D1_POINT_2F Scaled(D2D1_POINT_2F point) const {
    return D2D1::Point2F(point.x * scale_, point.y * scale_);
  }

  void Begin() {
    if (open_) return;
    sink_->BeginFigure(Scaled(current_), D2D1_FIGURE_BEGIN_FILLED);
    open_ = true;
    start_ = current_;
  }

  ID2D1GeometrySink* sink_;
  float scale_;
  bool open_ = false;
  D2D1_POINT_2F start_{0.0f, 0.0f};
  D2D1_POINT_2F current_{0.0f, 0.0f};
};

D2D1_POINT_2F Reflect(D2D1_POINT_2F control, D2D1_POINT_2F about) {
  return D2D1::Point2F(2.0f * about.x - control.x, 2.0f * about.y - control.y);
}

bool AddPath(std::string_view data, Figures* figures) {
  std::size_t at = 0;
  char command = 0;
  char previous = 0;
  D2D1_POINT_2F control{0.0f, 0.0f};
  for (;;) {
    SkipSeparators(data, &at);
    if (at >= data.size()) return true;
    const char c = data[at];
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
      command = c;
      ++at;
    } else if (command == 0 || command == 'z' || command == 'Z') {
      return false;
    }
    const bool relative = command >= 'a';
    const D2D1_POINT_2F current = figures->current();
    const auto point = [&](float x, float y) {
      return relative ? D2D1::Point2F(current.x + x, current.y + y) : D2D1::Point2F(x, y);
    };
    float v[7] = {};
    const auto read = [&](int count) {
      for (int i = 0; i < count; ++i) {
        if (!ReadNumber(data, &at, &v[i])) return false;
      }
      return true;
    };
    const char kind = static_cast<char>(command | 0x20);
    switch (kind) {
      case 'm':
        if (!read(2)) return false;
        figures->MoveTo(point(v[0], v[1]));
        command = relative ? 'l' : 'L';
        break;
      case 'l':
        if (!read(2)) return false;
        figures->LineTo(point(v[0], v[1]));
        break;
      case 'h':
        if (!read(1)) return false;
        figures->LineTo(D2D1::Point2F(relative ? current.x + v[0] : v[0], current.y));
        break;
      case 'v':
        if (!read(1)) return false;
        figures->LineTo(D2D1::Point2F(current.x, relative ? current.y + v[0] : v[0]));
        break;
      case 'c': {
        if (!read(6)) return false;
        const D2D1_POINT_2F second = point(v[2], v[3]);
        figures->CubicTo(point(v[0], v[1]), second, point(v[4], v[5]));
        control = second;
        break;
      }
      case 's': {
        if (!read(4)) return false;
        const D2D1_POINT_2F first = previous == 'c' || previous == 's' ? Reflect(control, current) : current;
        const D2D1_POINT_2F second = point(v[0], v[1]);
        figures->CubicTo(first, second, point(v[2], v[3]));
        control = second;
        break;
      }
      case 'q': {
        if (!read(4)) return false;
        const D2D1_POINT_2F quad = point(v[0], v[1]);
        figures->QuadraticTo(quad, point(v[2], v[3]));
        control = quad;
        break;
      }
      case 't': {
        if (!read(2)) return false;
        const D2D1_POINT_2F quad = previous == 'q' || previous == 't' ? Reflect(control, current) : current;
        figures->QuadraticTo(quad, point(v[0], v[1]));
        control = quad;
        break;
      }
      case 'a': {
        bool large = false;
        bool sweep = false;
        if (!read(3) || !ReadFlag(data, &at, &large) || !ReadFlag(data, &at, &sweep) || !ReadNumber(data, &at, &v[3]) ||
            !ReadNumber(data, &at, &v[4])) {
          return false;
        }
        figures->ArcTo(v[0], v[1], v[2], large, sweep, point(v[3], v[4]));
        break;
      }
      case 'z':
        figures->Close();
        break;
      default:
        return false;
    }
    previous = kind;
  }
}

std::vector<std::pair<std::string_view, std::string_view>> Attributes(std::string_view element) {
  std::vector<std::pair<std::string_view, std::string_view>> attributes;
  std::size_t at = 0;
  for (;;) {
    const std::size_t equals = element.find('=', at);
    if (equals == std::string_view::npos) break;
    std::size_t name_end = equals;
    while (name_end > at && IsSeparator(element[name_end - 1])) --name_end;
    std::size_t name_start = name_end;
    while (name_start > at && !IsSeparator(element[name_start - 1])) --name_start;
    const std::size_t open = element.find('"', equals);
    if (open == std::string_view::npos) break;
    const std::size_t close = element.find('"', open + 1);
    if (close == std::string_view::npos) break;
    attributes.emplace_back(element.substr(name_start, name_end - name_start),
                            element.substr(open + 1, close - open - 1));
    at = close + 1;
  }
  return attributes;
}

bool Number(const std::vector<std::pair<std::string_view, std::string_view>>& attributes, std::string_view name,
            float* value) {
  for (const auto& [key, text] : attributes) {
    if (key != name) continue;
    std::size_t at = 0;
    return ReadNumber(text, &at, value);
  }
  return false;
}

std::string_view Text(const std::vector<std::pair<std::string_view, std::string_view>>& attributes,
                      std::string_view name) {
  for (const auto& [key, text] : attributes) {
    if (key == name) return text;
  }
  return {};
}

void AddEllipse(Figures* figures, float cx, float cy, float rx, float ry) {
  figures->MoveTo(D2D1::Point2F(cx + rx, cy));
  figures->ArcTo(rx, ry, 0.0f, false, true, D2D1::Point2F(cx - rx, cy));
  figures->ArcTo(rx, ry, 0.0f, false, true, D2D1::Point2F(cx + rx, cy));
  figures->Close();
}

bool AddPoints(std::string_view points, bool closed, Figures* figures) {
  std::size_t at = 0;
  bool first = true;
  float x = 0.0f;
  float y = 0.0f;
  while (ReadNumber(points, &at, &x)) {
    if (!ReadNumber(points, &at, &y)) return false;
    if (first) {
      figures->MoveTo(D2D1::Point2F(x, y));
      first = false;
    } else {
      figures->LineTo(D2D1::Point2F(x, y));
    }
  }
  if (first) return false;
  if (closed) {
    figures->Close();
  } else {
    figures->End();
  }
  return true;
}

bool AddElement(std::string_view tag, std::string_view element, Figures* figures) {
  const auto attributes = Attributes(element);
  figures->StartElement();
  if (tag == "path") {
    const bool ok = AddPath(Text(attributes, "d"), figures);
    figures->End();
    return ok;
  }
  if (tag == "circle" || tag == "ellipse") {
    float cx = 0.0f, cy = 0.0f, rx = 0.0f, ry = 0.0f;
    Number(attributes, "cx", &cx);
    Number(attributes, "cy", &cy);
    if (tag == "circle") {
      if (!Number(attributes, "r", &rx)) return false;
      ry = rx;
    } else if (!Number(attributes, "rx", &rx) || !Number(attributes, "ry", &ry)) {
      return false;
    }
    AddEllipse(figures, cx, cy, rx, ry);
    return true;
  }
  if (tag == "rect") {
    float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f, rx = 0.0f, ry = 0.0f;
    Number(attributes, "x", &x);
    Number(attributes, "y", &y);
    if (!Number(attributes, "width", &width) || !Number(attributes, "height", &height)) return false;
    const bool has_rx = Number(attributes, "rx", &rx);
    const bool has_ry = Number(attributes, "ry", &ry);
    if (has_rx && !has_ry) ry = rx;
    if (has_ry && !has_rx) rx = ry;
    rx = std::fmin(rx, width / 2.0f);
    ry = std::fmin(ry, height / 2.0f);
    if (rx <= 0.0f || ry <= 0.0f) {
      figures->MoveTo(D2D1::Point2F(x, y));
      figures->LineTo(D2D1::Point2F(x + width, y));
      figures->LineTo(D2D1::Point2F(x + width, y + height));
      figures->LineTo(D2D1::Point2F(x, y + height));
    } else {
      figures->MoveTo(D2D1::Point2F(x + rx, y));
      figures->LineTo(D2D1::Point2F(x + width - rx, y));
      figures->ArcTo(rx, ry, 0.0f, false, true, D2D1::Point2F(x + width, y + ry));
      figures->LineTo(D2D1::Point2F(x + width, y + height - ry));
      figures->ArcTo(rx, ry, 0.0f, false, true, D2D1::Point2F(x + width - rx, y + height));
      figures->LineTo(D2D1::Point2F(x + rx, y + height));
      figures->ArcTo(rx, ry, 0.0f, false, true, D2D1::Point2F(x, y + height - ry));
      figures->LineTo(D2D1::Point2F(x, y + ry));
      figures->ArcTo(rx, ry, 0.0f, false, true, D2D1::Point2F(x + rx, y));
    }
    figures->Close();
    return true;
  }
  if (tag == "line") {
    float x1 = 0.0f, y1 = 0.0f, x2 = 0.0f, y2 = 0.0f;
    Number(attributes, "x1", &x1);
    Number(attributes, "y1", &y1);
    Number(attributes, "x2", &x2);
    Number(attributes, "y2", &y2);
    figures->MoveTo(D2D1::Point2F(x1, y1));
    figures->LineTo(D2D1::Point2F(x2, y2));
    figures->End();
    return true;
  }
  if (tag == "polyline" || tag == "polygon") return AddPoints(Text(attributes, "points"), tag == "polygon", figures);
  return false;
}

}

Icon IconFor(wchar_t glyph) {
  for (const Entry& entry : kPhosphorIcons) {
    if (entry.glyph == glyph) return Icon{entry.name, entry.svg};
  }
  return {};
}

bool BuildGeometry(ID2D1Factory* factory, std::string_view svg, ID2D1PathGeometry** geometry) {
  if (factory == nullptr || geometry == nullptr || svg.empty()) return false;
  *geometry = nullptr;
  ComPtr<ID2D1PathGeometry> path;
  ComPtr<ID2D1GeometrySink> sink;
  if (FAILED(factory->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return false;
  sink->SetFillMode(D2D1_FILL_MODE_WINDING);
  const bool phosphor_path = svg.front() == 'M';
  Figures figures(sink.Get(), phosphor_path ? 24.0f / 256.0f : 1.0f);
  bool ok = !phosphor_path || AddPath(svg, &figures);
  std::size_t at = 0;
  while (!phosphor_path && ok) {
    const std::size_t open = svg.find('<', at);
    if (open == std::string_view::npos) break;
    const std::size_t close = svg.find('>', open);
    if (close == std::string_view::npos) {
      ok = false;
      break;
    }
    const std::string_view element = svg.substr(open + 1, close - open - 1);
    std::size_t tag_end = 0;
    while (tag_end < element.size() && element[tag_end] >= 'a' && element[tag_end] <= 'z') ++tag_end;
    ok = AddElement(element.substr(0, tag_end), element.substr(tag_end), &figures);
    at = close + 1;
  }
  figures.End();
  if (FAILED(sink->Close()) || !ok) return false;
  *geometry = path.Detach();
  return true;
}

}
