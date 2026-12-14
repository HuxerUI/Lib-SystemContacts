import Foundation
import XCTest
@testable import SystemContacts

final class SystemContactsTests: XCTestCase {
  func testLimitedAccessPresenterObjCExportAndAvailability() {
    #if os(iOS)
    let cls: AnyClass? = NSClassFromString("HUXSystemContactsLimitedAccessPresenter")
    XCTAssertNotNil(cls, "HUXSystemContactsLimitedAccessPresenter must be exported to Objective-C runtime")
    if #available(iOS 18.0, *) {
      XCTAssertTrue(HUXSystemContactsLimitedAccessPresenter.isSupported())
    } else {
      XCTAssertFalse(HUXSystemContactsLimitedAccessPresenter.isSupported())
    }
    #endif
  }
}
