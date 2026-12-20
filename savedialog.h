// Copyright (C) 2026 indy256
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "imageio.h"

#include <optional>

class QWidget;

std::optional<SaveOptions> chooseSaveOptions(QWidget *parent, const SaveSource &source);
