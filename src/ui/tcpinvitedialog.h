#pragma once

#include "commlink/core/dataformat.h"

class NetworkSession;
class QWidget;

bool showTcpInviteDialog(QWidget* parent, NetworkSession& session, DataFormatType format);
