import Contacts
import Foundation

#if os(iOS) && canImport(UIKit) && canImport(SwiftUI) && canImport(ContactsUI)
import ContactsUI
import SwiftUI
import UIKit

@available(iOS 18.0, *)
private struct ContactAccessPickerHostView: View {
  @State private var presented = false
  @State private var didAppear = false
  let onComplete: ([String]) -> Void

  var body: some View {
    Color.clear
      .ignoresSafeArea()
      .onAppear {
        if !didAppear {
          didAppear = true
          presented = true
        }
      }
      .contactAccessPicker(isPresented: $presented) { identifiers in
        onComplete(identifiers)
      }
      .onChange(of: presented) { _, isPresented in
        if didAppear && !isPresented {
          onComplete([])
        }
      }
  }
}

@objc(HUXSystemContactsLimitedAccessPresenter)
public final class HUXSystemContactsLimitedAccessPresenter: NSObject {
  @objc public static func isSupported() -> Bool {
    if #available(iOS 18.0, *) {
      return true
    }
    return false
  }

  @objc public static func present(
    from presenter: UIViewController,
    completion: @escaping (_ authorizationStatusRaw: Int, _ newlyAuthorizedIds: [String], _ errorMessage: String?) -> Void
  ) -> (@convention(block) () -> Void)? {
    guard #available(iOS 18.0, *) else {
      completion(CNContactStore.authorizationStatus(for: .contacts).rawValue, [], "iOS 18 or newer is required")
      return nil
    }

    var settled = false
    weak var hostingRef: UIViewController?

    let finish: ([String], String?) -> Void = { ids, errorMessage in
      guard !settled else { return }
      settled = true
      let statusRaw = CNContactStore.authorizationStatus(for: .contacts).rawValue
      let deliver = {
        completion(statusRaw, ids, errorMessage)
      }
      if let host = hostingRef, host.presentingViewController != nil {
        host.dismiss(animated: false, completion: deliver)
      } else {
        deliver()
      }
    }

    let host = UIHostingController(
      rootView: ContactAccessPickerHostView { identifiers in
        DispatchQueue.main.async {
          finish(identifiers, nil)
        }
      }
    )
    host.view.backgroundColor = .clear
    host.modalPresentationStyle = .overFullScreen
    hostingRef = host

    presenter.present(host, animated: false, completion: nil)

    return {
      DispatchQueue.main.async {
        if !settled {
          settled = true
          hostingRef?.dismiss(animated: false, completion: nil)
        }
      }
    }
  }
}
#endif
