// This file is part of the "Irrlicht Engine".
// For conditions of distribution and use, see copyright notice in irrlicht.h

#ifndef __C_LIVE_DEVICE_OBJECTS_H_INCLUDED__
#define __C_LIVE_DEVICE_OBJECTS_H_INCLUDED__

#include <memory>
#include <mutex>
#include <unordered_set>

namespace irr
{
namespace video
{

//! A texture or hardware buffer that gives its device objects back when told to.
class IDeviceObject
{
public:
	//! Called once, by the destructor or by the driver going away first. The driver is still
	//! usable; the object must not touch it after returning.
	virtual void releaseDeviceObjects() = 0;

protected:
	~IDeviceObject() {}
};

//! Every live device object of a driver. An application may keep a mesh or a texture past the
//! end of its driver; releaseAll() then empties it while the device still exists.
class CLiveDeviceObjects
{
public:
	//! Member of a device object, registered for as long as the object owns something.
	class CLink
	{
	public:
		CLink(const std::shared_ptr<CLiveDeviceObjects>& owner, IDeviceObject& object)
			: Owner(owner), Object(object)
		{
			std::lock_guard<std::mutex> lock(Owner->Mutex);
			Owner->Links.insert(this);
		}

		~CLink() { leave(); }

		//! True the first time, unless the driver has already emptied the object.
		bool leave()
		{
			std::lock_guard<std::mutex> lock(Owner->Mutex);
			return Owner->Links.erase(this) != 0;
		}

	private:
		friend class CLiveDeviceObjects;
		CLink(const CLink&);
		CLink& operator=(const CLink&);

		std::shared_ptr<CLiveDeviceObjects> Owner;
		IDeviceObject& Object;
	};

	void releaseAll()
	{
		std::unordered_set<CLink*> links;
		{
			std::lock_guard<std::mutex> lock(Mutex);
			links.swap(Links);
		}
		for (CLink* link : links)
			link->Object.releaseDeviceObjects();
	}

private:
	std::mutex Mutex;
	std::unordered_set<CLink*> Links;
};

} // end namespace video
} // end namespace irr

#endif
