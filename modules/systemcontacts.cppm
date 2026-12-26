// Re-export the public SystemContacts C++20 API under the stable SystemContacts module name.

module;

#include <typeinfo>
#include <huxerui/systemcontacts.h>

export module huxerui.systemcontacts;

export import huxerui;

export namespace huxerui::systemcontacts {
    using huxerui::systemcontacts::ContactsErrorCode;
    using huxerui::systemcontacts::ContactsError;
    using huxerui::systemcontacts::ContactsResult;
    using huxerui::systemcontacts::ContactField;
    using huxerui::systemcontacts::ContactFieldMask;
    using huxerui::systemcontacts::operator|;
    using huxerui::systemcontacts::operator&;
    using huxerui::systemcontacts::ContactsCapabilities;
    using huxerui::systemcontacts::ContactId;
    using huxerui::systemcontacts::ContactLabelKind;
    using huxerui::systemcontacts::ContactLabel;
    using huxerui::systemcontacts::StructuredName;
    using huxerui::systemcontacts::PhoneNumber;
    using huxerui::systemcontacts::ContactEmail;
    using huxerui::systemcontacts::PostalAddress;
    using huxerui::systemcontacts::Organization;
    using huxerui::systemcontacts::PartialDate;
    using huxerui::systemcontacts::ContactUrl;
    using huxerui::systemcontacts::ContactPhoto;
    using huxerui::systemcontacts::Contact;
    using huxerui::systemcontacts::AccessScope;
    using huxerui::systemcontacts::ContactSortOrder;
    using huxerui::systemcontacts::ContactQuery;
    using huxerui::systemcontacts::ContactPage;
    using huxerui::systemcontacts::ContactPickOptions;
    using huxerui::systemcontacts::ContactPickResult;
    using huxerui::systemcontacts::LimitedAccessExpansionResult;
    using huxerui::systemcontacts::ContactsChangedEvent;
    using huxerui::systemcontacts::ChangeSubscription;
    using huxerui::systemcontacts::SystemContacts;
    using huxerui::systemcontacts::Install;
}

export namespace huxerui::systemcontacts::ContactFields {
    using huxerui::systemcontacts::ContactFields::Basic;
    using huxerui::systemcontacts::ContactFields::Communication;
    using huxerui::systemcontacts::ContactFields::DefaultQuery;
    using huxerui::systemcontacts::ContactFields::Standard;
}
