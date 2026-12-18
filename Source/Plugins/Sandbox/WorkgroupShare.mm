#import <Foundation/Foundation.h>
#include <mach/mach.h>
#include <servers/bootstrap.h>
#include <os/workgroup.h>
#include "WorkgroupShare.h"
#include "../AuWorkgroup.h"

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

namespace stagerack::sandbox::wg
{

namespace
{
    struct Request { mach_msg_header_t head; };
    struct RequestRecv { Request m; mach_msg_trailer_t trailer; };

    struct Reply
    {
        mach_msg_header_t head;
        mach_msg_body_t body;
        mach_msg_port_descriptor_t port;
    };
    struct ReplyRecv { Reply m; mach_msg_trailer_t trailer; };
    struct EmptyReply { mach_msg_header_t head; };
}

struct Server::Impl
{
    mach_port_t receivePort = MACH_PORT_NULL;
    std::unique_ptr<std::thread> thread;
};

Server::Server (const juce::String& name) : impl (std::make_unique<Impl>())
{
    if (mach_port_allocate (mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &impl->receivePort) != KERN_SUCCESS)
        return;
    mach_port_insert_right (mach_task_self(), impl->receivePort, impl->receivePort, MACH_MSG_TYPE_MAKE_SEND);

    if (bootstrap_register (bootstrap_port, const_cast<char*> (("com.bio.stagerack." + name).toRawUTF8()), impl->receivePort) != KERN_SUCCESS)
        return;

    running = true;
    auto port = impl->receivePort;
    impl->thread = std::make_unique<std::thread> ([this, port]
    {
        while (running.load())
        {
            RequestRecv rq {};
            const auto kr = mach_msg (&rq.m.head, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof (rq), port, 400, MACH_PORT_NULL);
            if (kr != MACH_MSG_SUCCESS || rq.m.head.msgh_remote_port == MACH_PORT_NULL)
                continue;

            auto* group = (os_workgroup_t) auwg::current.load();
            mach_port_t wgPort = MACH_PORT_NULL;
            const bool have = group != nullptr && os_workgroup_copy_port (group, &wgPort) == 0 && wgPort != MACH_PORT_NULL;

            if (have)
            {
                Reply r {};
                r.head.msgh_bits = MACH_MSGH_BITS_SET (MACH_MSG_TYPE_MOVE_SEND_ONCE, 0, 0, MACH_MSGH_BITS_COMPLEX);
                r.head.msgh_size = sizeof (r);
                r.head.msgh_remote_port = rq.m.head.msgh_remote_port;
                r.head.msgh_id = 1;
                r.body.msgh_descriptor_count = 1;
                r.port.name = wgPort;
                r.port.disposition = MACH_MSG_TYPE_MOVE_SEND;
                r.port.type = MACH_MSG_PORT_DESCRIPTOR;
                mach_msg (&r.head, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof (r), 0, MACH_PORT_NULL, 200, MACH_PORT_NULL);
            }
            else
            {
                EmptyReply e {};
                e.head.msgh_bits = MACH_MSGH_BITS (MACH_MSG_TYPE_MOVE_SEND_ONCE, 0);
                e.head.msgh_size = sizeof (e);
                e.head.msgh_remote_port = rq.m.head.msgh_remote_port;
                e.head.msgh_id = 0;
                mach_msg (&e.head, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof (e), 0, MACH_PORT_NULL, 200, MACH_PORT_NULL);
            }
        }
    });
}

Server::~Server()
{
    running = false;
    if (impl->thread != nullptr)
        impl->thread->join();
    if (impl->receivePort != MACH_PORT_NULL)
        mach_port_mod_refs (mach_task_self(), impl->receivePort, MACH_PORT_RIGHT_RECEIVE, -1);
}

void* fetch (const juce::String& name)
{
    mach_port_t service = MACH_PORT_NULL;
    if (bootstrap_look_up (bootstrap_port, ("com.bio.stagerack." + name).toRawUTF8(), &service) != KERN_SUCCESS)
        return nullptr;

    mach_port_t reply = MACH_PORT_NULL;
    mach_port_allocate (mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &reply);

    Request rq {};
    rq.head.msgh_bits = MACH_MSGH_BITS (MACH_MSG_TYPE_COPY_SEND, MACH_MSG_TYPE_MAKE_SEND_ONCE);
    rq.head.msgh_size = sizeof (rq);
    rq.head.msgh_remote_port = service;
    rq.head.msgh_local_port = reply;
    rq.head.msgh_id = 100;

    void* result = nullptr;
    if (mach_msg (&rq.head, MACH_SEND_MSG | MACH_SEND_TIMEOUT, sizeof (rq), 0, MACH_PORT_NULL, 1000, MACH_PORT_NULL) == MACH_MSG_SUCCESS)
    {
        ReplyRecv rr {};
        if (mach_msg (&rr.m.head, MACH_RCV_MSG | MACH_RCV_TIMEOUT, 0, sizeof (rr), reply, 1500, MACH_PORT_NULL) == MACH_MSG_SUCCESS
            && (rr.m.head.msgh_bits & MACH_MSGH_BITS_COMPLEX) != 0 && rr.m.body.msgh_descriptor_count == 1)
        {
            result = (void*) os_workgroup_create_with_port ("StageRack plugin audio", rr.m.port.name);
            mach_port_deallocate (mach_task_self(), rr.m.port.name);
        }
    }

    mach_port_mod_refs (mach_task_self(), reply, MACH_PORT_RIGHT_RECEIVE, -1);
    mach_port_deallocate (mach_task_self(), service);
    return result;
}

struct Membership::Impl
{
    os_workgroup_t group = nullptr;
    os_workgroup_join_token_s token {};
};

Membership::Membership (void* workgroup) : impl (std::make_unique<Impl>())
{
    if (workgroup == nullptr)
        return;
    impl->group = (os_workgroup_t) workgroup;
    err = os_workgroup_join (impl->group, &impl->token);
    ok = (err == 0);
}

Membership::~Membership()
{
    if (ok)
        os_workgroup_leave (impl->group, &impl->token);
}

void release (void* workgroup)
{
    if (workgroup != nullptr)
        CFRelease (workgroup);
}

} // namespace stagerack::sandbox::wg
