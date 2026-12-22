#include "CNullDriverCommon.h"
#include "CCommandBufferDriver.h"
#include "os.h"
irr::video::IVideoDriver* irr::video::CNullDriverCommon::createDeferredContext()
{
	return new CCommandBufferDriver(this);
}

void irr::video::CNullDriverCommon::executeDeferredContext(IDeferredContext* context)
{
	if (context) context->execute(this);
}

void irr::video::CNullDriverCommon::refuseFence()
{
	if (!WarnedFence)
		os::Printer::log("Fences need EVDF_FENCES, and the driver itself rather than a deferred context", ELL_WARNING);
	WarnedFence = true;
}

irr::u64 irr::video::CNullDriverCommon::insertFence()
{
	refuseFence();
	return 0;
}

bool irr::video::CNullDriverCommon::isTicketDone(u64 ticket)
{
	if (ticket)
		refuseFence();
	return ticket == 0;
}

bool irr::video::CNullDriverCommon::waitForTicket(u64 ticket)
{
	return CNullDriverCommon::isTicketDone(ticket);
}
