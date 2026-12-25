add_test([=[ApiKey.KeepsTheKeyExactlyAsGiven]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ApiKey.KeepsTheKeyExactlyAsGiven]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ApiKey.KeepsTheKeyExactlyAsGiven]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/api_key_test.cpp:32]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ApiKey.RefusesEmptyAndWhitespaceOnlyText]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ApiKey.RefusesEmptyAndWhitespaceOnlyText]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ApiKey.RefusesEmptyAndWhitespaceOnlyText]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/api_key_test.cpp:43]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ApiKey.CharactersThatOnlyLookBlankAreKept]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ApiKey.CharactersThatOnlyLookBlankAreKept]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ApiKey.CharactersThatOnlyLookBlankAreKept]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/api_key_test.cpp:73]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ApiKey.RefusesInvalidUtf8]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ApiKey.RefusesInvalidUtf8]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ApiKey.RefusesInvalidUtf8]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/api_key_test.cpp:85]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ApiKey.ThePrintedFormHidesTheKey]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ApiKey.ThePrintedFormHidesTheKey]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ApiKey.ThePrintedFormHidesTheKey]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/api_key_test.cpp:113]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ApiKey.CopiesAreEqualAndMovingLeavesTheSourceUnchanged]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ApiKey.CopiesAreEqualAndMovingLeavesTheSourceUnchanged]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ApiKey.CopiesAreEqualAndMovingLeavesTheSourceUnchanged]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/api_key_test.cpp:122]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Text.TrimRemovesUnicodeWhitespaceFromBothEnds]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Text.TrimRemovesUnicodeWhitespaceFromBothEnds]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Text.TrimRemovesUnicodeWhitespaceFromBothEnds]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/api_key_test.cpp:135]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Text.Utf8ValidationRefusesSurrogatesOverlongFormsAndInvalidBytes]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Text.Utf8ValidationRefusesSurrogatesOverlongFormsAndInvalidBytes]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Text.Utf8ValidationRefusesSurrogatesOverlongFormsAndInvalidBytes]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/api_key_test.cpp:157]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelId.AcceptsLettersDigitsDashesDotsAndUnderscores]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelId.AcceptsLettersDigitsDashesDotsAndUnderscores]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelId.AcceptsLettersDigitsDashesDotsAndUnderscores]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/api_key_test.cpp:166]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelId.RefusesAnythingElse]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelId.RefusesAnythingElse]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelId.RefusesAnythingElse]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/api_key_test.cpp:174]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ClassificationRequest.KeepsTheLineExactlyAsGiven]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ClassificationRequest.KeepsTheLineExactlyAsGiven]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ClassificationRequest.KeepsTheLineExactlyAsGiven]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/reply_types_test.cpp:134]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[RequestKind.HasTheThreeNamesOfTheReply]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=RequestKind.HasTheThreeNamesOfTheReply]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[RequestKind.HasTheThreeNamesOfTheReply]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/reply_types_test.cpp:145]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ReplySource.IsTheLocalStandInUnlessSaidOtherwise]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ReplySource.IsTheLocalStandInUnlessSaidOtherwise]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ReplySource.IsTheLocalStandInUnlessSaidOtherwise]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/reply_types_test.cpp:153]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[RequestClassifier.SendsTheLineAsTypedAndReturnsTheProvidersAnswer]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=RequestClassifier.SendsTheLineAsTypedAndReturnsTheProvidersAnswer]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[RequestClassifier.SendsTheLineAsTypedAndReturnsTheProvidersAnswer]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/reply_types_test.cpp:162]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[RequestClassifier.ABlankLineAsksNothing]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=RequestClassifier.ABlankLineAsksNothing]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[RequestClassifier.ABlankLineAsksNothing]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/reply_types_test.cpp:180]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[RequestClassifier.PassesItsStopToTheProvider]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=RequestClassifier.PassesItsStopToTheProvider]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[RequestClassifier.PassesItsStopToTheProvider]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/reply_types_test.cpp:192]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[LocalStandIn.ClassifiesEveryRequestAsCommandAssistanceAtOnce]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=LocalStandIn.ClassifiesEveryRequestAsCommandAssistanceAtOnce]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[LocalStandIn.ClassifiesEveryRequestAsCommandAssistanceAtOnce]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/reply_types_test.cpp:201]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[LocalStandIn.WaitsBeforeGivingCommands]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=LocalStandIn.WaitsBeforeGivingCommands]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[LocalStandIn.WaitsBeforeGivingCommands]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/reply_types_test.cpp:213]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Classification.TheRequestHoldsTheInstructionsAndTheLineExactlyAndNothingElse]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Classification.TheRequestHoldsTheInstructionsAndTheLineExactlyAndNothingElse]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Classification.TheRequestHoldsTheInstructionsAndTheLineExactlyAndNothingElse]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:101]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Classification.EachKnownModelIsAskedForTheLeastThinkingItAllowsAndNoOtherModelIsUsed]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Classification.EachKnownModelIsAskedForTheLeastThinkingItAllowsAndNoOtherModelIsUsed]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Classification.EachKnownModelIsAskedForTheLeastThinkingItAllowsAndNoOtherModelIsUsed]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:136]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Classification.TheLineIsEscapedOnlyWhereJsonRequires]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Classification.TheLineIsEscapedOnlyWhereJsonRequires]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Classification.TheLineIsEscapedOnlyWhereJsonRequires]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:207]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Classification.ABlankLineSendsNothing]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Classification.ABlankLineSendsNothing]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Classification.ABlankLineSendsNothing]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:222]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Classification.EachNameIsMappedToItsKind]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Classification.EachNameIsMappedToItsKind]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Classification.EachNameIsMappedToItsKind]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:234]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Classification.AnythingButExactlyOneOfTheThreeNamesIsRefused]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Classification.AnythingButExactlyOneOfTheThreeNamesIsRefused]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Classification.AnythingButExactlyOneOfTheThreeNamesIsRefused]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:251]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Classification.StreamedTextIsCollectedWithoutThinkingOrKeepAlives]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Classification.StreamedTextIsCollectedWithoutThinkingOrKeepAlives]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Classification.StreamedTextIsCollectedWithoutThinkingOrKeepAlives]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:294]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Classification.TheLastLineIsReadWithoutALineFeed]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Classification.TheLastLineIsReadWithoutALineFeed]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Classification.TheLastLineIsReadWithoutALineFeed]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:347]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Classification.NothingIsRetried]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Classification.NothingIsRetried]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Classification.NothingIsRetried]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:355]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Classification.ARequestsOwnStopEndsItAndSendsNothingWhenFirst]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Classification.ARequestsOwnStopEndsItAndSendsNothingWhenFirst]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Classification.ARequestsOwnStopEndsItAndSendsNothingWhenFirst]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:592]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[AnthropicProvider.FailuresBecomeMessagesThatNeverShowTheKey]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=AnthropicProvider.FailuresBecomeMessagesThatNeverShowTheKey]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[AnthropicProvider.FailuresBecomeMessagesThatNeverShowTheKey]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:371]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[AnthropicProvider.AnApiMessageIsShortenedToTwoHundredCharacters]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=AnthropicProvider.AnApiMessageIsShortenedToTwoHundredCharacters]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[AnthropicProvider.AnApiMessageIsShortenedToTwoHundredCharacters]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:426]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[AnthropicProvider.KeepAliveEventsAndUnfinishedLinesDoNotOutlastTheTimeLimit]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=AnthropicProvider.KeepAliveEventsAndUnfinishedLinesDoNotOutlastTheTimeLimit]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[AnthropicProvider.KeepAliveEventsAndUnfinishedLinesDoNotOutlastTheTimeLimit]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:441]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[AnthropicProvider.LongLinesAndLongRepliesAreRefused]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=AnthropicProvider.LongLinesAndLongRepliesAreRefused]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[AnthropicProvider.LongLinesAndLongRepliesAreRefused]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:464]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[AnthropicProvider.DeeplyNestedJsonIsRefused]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=AnthropicProvider.DeeplyNestedJsonIsRefused]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[AnthropicProvider.DeeplyNestedJsonIsRefused]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:489]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[AnthropicProvider.WithoutAKeyNothingIsSent]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=AnthropicProvider.WithoutAKeyNothingIsSent]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[AnthropicProvider.WithoutAKeyNothingIsSent]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:504]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[AnthropicProvider.NamesTheModelAsItsSource]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=AnthropicProvider.NamesTheModelAsItsSource]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[AnthropicProvider.NamesTheModelAsItsSource]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:515]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[AnthropicProvider.ARequestPrintsWithoutItsHeaderValuesOrBody]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=AnthropicProvider.ARequestPrintsWithoutItsHeaderValuesOrBody]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[AnthropicProvider.ARequestPrintsWithoutItsHeaderValuesOrBody]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:526]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[AnthropicProvider.StopIsSafeToCallRepeatedlyAndBeforeAnyRequestAndThenNothingIsSent]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=AnthropicProvider.StopIsSafeToCallRepeatedlyAndBeforeAnyRequestAndThenNothingIsSent]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[AnthropicProvider.StopIsSafeToCallRepeatedlyAndBeforeAnyRequestAndThenNothingIsSent]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:544]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[AnthropicProvider.StopEndsARequestInProgressFromAnotherThread]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=AnthropicProvider.StopEndsARequestInProgressFromAnotherThread]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[AnthropicProvider.StopEndsARequestInProgressFromAnotherThread]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:558]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelList.OneGetRequestReadsTheModelsInTheApisOrder]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelList.OneGetRequestReadsTheModelsInTheApisOrder]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelList.OneGetRequestReadsTheModelsInTheApisOrder]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:714]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelList.PagesAreFollowedAfterTheLastIdAndRepeatsAreDropped]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelList.PagesAreFollowedAfterTheLastIdAndRepeatsAreDropped]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelList.PagesAreFollowedAfterTheLastIdAndRepeatsAreDropped]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:742]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelList.AListLongerThanThePageLimitIsAnErrorNotAPartialList]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelList.AListLongerThanThePageLimitIsAnErrorNotAPartialList]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelList.AListLongerThanThePageLimitIsAnErrorNotAPartialList]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:765]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelList.AFailedLaterPageFailsTheWholeList]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelList.AFailedLaterPageFailsTheWholeList]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelList.AFailedLaterPageFailsTheWholeList]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:780]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelList.EntriesWithoutAUsableIdAreSkipped]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelList.EntriesWithoutAUsableIdAreSkipped]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelList.EntriesWithoutAUsableIdAreSkipped]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:789]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelList.StructuredOutputsCountOnlyWhenTheApiSaysTrue]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelList.StructuredOutputsCountOnlyWhenTheApiSaysTrue]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelList.StructuredOutputsCountOnlyWhenTheApiSaysTrue]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:810]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelList.DisplayNamesKeepOnlyCharactersThatAreSafeToShow]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelList.DisplayNamesKeepOnlyCharactersThatAreSafeToShow]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelList.DisplayNamesKeepOnlyCharactersThatAreSafeToShow]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:832]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelList.APageNotInTheExpectedFormIsRefused]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelList.APageNotInTheExpectedFormIsRefused]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelList.APageNotInTheExpectedFormIsRefused]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:866]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelList.FailuresBecomeMessagesThatNeverShowTheKey]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelList.FailuresBecomeMessagesThatNeverShowTheKey]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelList.FailuresBecomeMessagesThatNeverShowTheKey]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:893]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelList.APageLargerThanTheLimitIsRefused]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelList.APageLargerThanTheLimitIsRefused]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelList.APageLargerThanTheLimitIsRefused]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:928]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelList.AStopBeforeTheListSendsNothing]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelList.AStopBeforeTheListSendsNothing]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelList.AStopBeforeTheListSendsNothing]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:938]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ModelList.AStopFromAnotherThreadEndsTheWait]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ModelList.AStopFromAnotherThreadEndsTheWait]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ModelList.AStopFromAnotherThreadEndsTheWait]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/anthropic_test.cpp:949]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.SendsTheRequestAndPassesOnTheBodyAsItArrives]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.SendsTheRequestAndPassesOnTheBodyAsItArrives]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.SendsTheRequestAndPassesOnTheBodyAsItArrives]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:306]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.AGetRequestSendsNoBody]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.AGetRequestSendsNoBody]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.AGetRequestSendsNoBody]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:338]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.AGetRequestWithABodyIsRefusedBeforeConnecting]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.AGetRequestWithABodyIsRefusedBeforeConnecting]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.AGetRequestWithABodyIsRefusedBeforeConnecting]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:365]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.AnErrorStatusIsAResponseToo]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.AnErrorStatusIsAResponseToo]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.AnErrorStatusIsAResponseToo]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:382]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.TheSinkCanStopTheTransfer]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.TheSinkCanStopTheTransfer]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.TheSinkCanStopTheTransfer]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:397]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.ASinkThatThrowsEndsTheTransfer]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.ASinkThatThrowsEndsTheTransfer]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.ASinkThatThrowsEndsTheTransfer]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:416]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.APeerThatDisconnectsIsReported]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.APeerThatDisconnectsIsReported]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.APeerThatDisconnectsIsReported]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:437]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.SilenceLongerThanTheIdleLimitEndsTheTransfer]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.SilenceLongerThanTheIdleLimitEndsTheTransfer]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.SilenceLongerThanTheIdleLimitEndsTheTransfer]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:463]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.DataTricklingInStaysWithinTheIdleLimitButNotTheOverallLimit]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.DataTricklingInStaysWithinTheIdleLimitButNotTheOverallLimit]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.DataTricklingInStaysWithinTheIdleLimitButNotTheOverallLimit]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:483]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.ARefusedConnectionIsAnOperatingSystemError]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.ARefusedConnectionIsAnOperatingSystemError]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.ARefusedConnectionIsAnOperatingSystemError]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:508]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.PlainHttpIsRefusedUnlessAllowed]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.PlainHttpIsRefusedUnlessAllowed]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.PlainHttpIsRefusedUnlessAllowed]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:527]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.AStopRequestedBeforehandSendsNothing]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.AStopRequestedBeforehandSendsNothing]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.AStopRequestedBeforehandSendsNothing]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:590]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.AStopEndsATransferWaitingForTheResponse]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.AStopEndsATransferWaitingForTheResponse]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.AStopEndsATransferWaitingForTheResponse]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:608]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.AStopEndsATransferWhoseResponseHasStarted]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.AStopEndsATransferWhoseResponseHasStarted]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.AStopEndsATransferWhoseResponseHasStarted]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:634]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.AStopEndsATransferThatIsStillConnecting]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.AStopEndsATransferThatIsStillConnecting]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.AStopEndsATransferThatIsStillConnecting]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:669]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CurlTransport.StoppingTheProviderEndsARequestToAServerThatNeverAnswers]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CurlTransport.StoppingTheProviderEndsARequestToAServerThatNeverAnswers]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CurlTransport.StoppingTheProviderEndsARequestToAServerThatNeverAnswers]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/curl_transport_test.cpp:742]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[FactValue.KeepsOrdinaryValues]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=FactValue.KeepsOrdinaryValues]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[FactValue.KeepsOrdinaryValues]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:47]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[FactValue.AMissingOrBlankValueIsUnknown]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=FactValue.AMissingOrBlankValueIsUnknown]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[FactValue.AMissingOrBlankValueIsUnknown]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:57]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[FactValue.SurroundingSpacesAndTabsAreRemoved]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=FactValue.SurroundingSpacesAndTabsAreRemoved]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[FactValue.SurroundingSpacesAndTabsAreRemoved]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:65]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[FactValue.AnythingButPrintableAsciiMakesTheValueUnknown]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=FactValue.AnythingButPrintableAsciiMakesTheValueUnknown]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[FactValue.AnythingButPrintableAsciiMakesTheValueUnknown]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:71]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[FactValue.ALongValueIsCutTo64Characters]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=FactValue.ALongValueIsCutTo64Characters]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[FactValue.ALongValueIsCutTo64Characters]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:98]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[MachineFingerprint.ByDefaultEveryFactIsUnknown]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=MachineFingerprint.ByDefaultEveryFactIsUnknown]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[MachineFingerprint.ByDefaultEveryFactIsUnknown]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:114]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[MachineFingerprint.KeepsEachFactInItsOwnField]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=MachineFingerprint.KeepsEachFactInItsOwnField]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[MachineFingerprint.KeepsEachFactInItsOwnField]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:125]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[MachineFingerprint.ChecksEveryFact]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=MachineFingerprint.ChecksEveryFact]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[MachineFingerprint.ChecksEveryFact]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:135]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[MachineFingerprint.TheBashVersionIsCheckedWhenItIsSet]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=MachineFingerprint.TheBashVersionIsCheckedWhenItIsSet]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[MachineFingerprint.TheBashVersionIsCheckedWhenItIsSet]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:152]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[FormatFingerprint.IsTheFixedSystemBlock]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=FormatFingerprint.IsTheFixedSystemBlock]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[FormatFingerprint.IsTheFixedSystemBlock]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:167]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[FormatFingerprint.HoldsExactlyTheFiveApprovedFieldsInOrder]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=FormatFingerprint.HoldsExactlyTheFiveApprovedFieldsInOrder]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[FormatFingerprint.HoldsExactlyTheFiveApprovedFieldsInOrder]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:178]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[FormatFingerprint.UnknownFactsAreWrittenAsUnknown]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=FormatFingerprint.UnknownFactsAreWrittenAsUnknown]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[FormatFingerprint.UnknownFactsAreWrittenAsUnknown]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:190]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[FormatFingerprint.NoFactCanAddALineOrAnEscapeSequence]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=FormatFingerprint.NoFactCanAddALineOrAnEscapeSequence]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[FormatFingerprint.NoFactCanAddALineOrAnEscapeSequence]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:201]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[FormatFingerprint.IsBoundedInSize]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=FormatFingerprint.IsBoundedInSize]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[FormatFingerprint.IsBoundedInSize]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/fingerprint_test.cpp:223]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.TheRequestHoldsTheInstructionsTheFingerprintAndTheLineAndNothingElse]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.TheRequestHoldsTheInstructionsTheFingerprintAndTheLineAndNothingElse]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.TheRequestHoldsTheInstructionsTheFingerprintAndTheLineAndNothingElse]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:163]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.TheFingerprintIsTheFormattersBlockEvenWithUnknownFacts]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.TheFingerprintIsTheFormattersBlockEvenWithUnknownFacts]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.TheFingerprintIsTheFormattersBlockEvenWithUnknownFacts]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:199]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.TheLineIsSentExactlyAsTypedInItsOwnBlock]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.TheLineIsSentExactlyAsTypedInItsOwnBlock]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.TheLineIsSentExactlyAsTypedInItsOwnBlock]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:209]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.EachRequestStandsAlone]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.EachRequestStandsAlone]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.EachRequestStandsAlone]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:229]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.ABlankLineSendsNothing]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.ABlankLineSendsNothing]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.ABlankLineSendsNothing]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:254]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.WithoutAKeyOrAfterStopNothingIsSent]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.WithoutAKeyOrAfterStopNothingIsSent]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.WithoutAKeyOrAfterStopNothingIsSent]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:265]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.ARequestsOwnStopEndsItAloneAndLaterRequestsAreStillSent]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.ARequestsOwnStopEndsItAloneAndLaterRequestsAreStillSent]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.ARequestsOwnStopEndsItAloneAndLaterRequestsAreStillSent]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:277]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.AcceptsOneCommandWithItsDescription]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.AcceptsOneCommandWithItsDescription]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.AcceptsOneCommandWithItsDescription]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:324]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.AcceptsUnableWithAReason]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.AcceptsUnableWithAReason]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.AcceptsUnableWithAReason]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:337]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.CommandsAreKeptAsUntrustedTextNotJudgedHere]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.CommandsAreKeptAsUntrustedTextNotJudgedHere]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.CommandsAreKeptAsUntrustedTextNotJudgedHere]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:346]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.ADescriptionMayHoldAtMost256Characters]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.ADescriptionMayHoldAtMost256Characters]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.ADescriptionMayHoldAtMost256Characters]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:360]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.EveryReplyThatBreaksTheSchemaIsRefusedWhole]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.EveryReplyThatBreaksTheSchemaIsRefusedWhole]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.EveryReplyThatBreaksTheSchemaIsRefusedWhole]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:391]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.ARefusalNeverQuotesTheReply]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.ARefusalNeverQuotesTheReply]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.ARefusalNeverQuotesTheReply]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:455]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.AMalformedReplyIsCorrectedOnceWithTheSameRequest]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.AMalformedReplyIsCorrectedOnceWithTheSameRequest]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.AMalformedReplyIsCorrectedOnceWithTheSameRequest]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:488]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.AFailedCorrectionIsFinal]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.AFailedCorrectionIsFinal]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.AFailedCorrectionIsFinal]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:515]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.OnlyABrokenFormIsTriedAgain]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.OnlyABrokenFormIsTriedAgain]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.OnlyABrokenFormIsTriedAgain]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:535]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.AStopEndsTheCorrectionAndAStoppedRequestIsNotCorrected]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.AStopEndsTheCorrectionAndAStoppedRequestIsNotCorrected]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.AStopEndsTheCorrectionAndAStoppedRequestIsNotCorrected]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:572]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.ARefusedOrCutOffReplyIsNeverParsed]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.ARefusedOrCutOffReplyIsNeverParsed]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.ARefusedOrCutOffReplyIsNeverParsed]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:616]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.FailuresUseTheProvidersMessagesAndNeverShowTheKey]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.FailuresUseTheProvidersMessagesAndNeverShowTheKey]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.FailuresUseTheProvidersMessagesAndNeverShowTheKey]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:634]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.TheLocalStandInStopsWaitingWhenItsRequestIsStopped]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.TheLocalStandInStopsWaitingWhenItsRequestIsStopped]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.TheLocalStandInStopsWaitingWhenItsRequestIsStopped]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:653]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[CommandGeneration.TheLocalStandInGivesAFixedCommandAndSendsNothing]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=CommandGeneration.TheLocalStandInGivesAFixedCommandAndSendsNothing]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[CommandGeneration.TheLocalStandInGivesAFixedCommandAndSendsNothing]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:672]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Refinement.SendsTheRequestTheCorrectionsAndTheCommandAndNothingElse]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Refinement.SendsTheRequestTheCorrectionsAndTheCommandAndNothingElse]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Refinement.SendsTheRequestTheCorrectionsAndTheCommandAndNothingElse]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:703]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Refinement.KeepsTheFiveNewestEarlierCorrections]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Refinement.KeepsTheFiveNewestEarlierCorrections]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Refinement.KeepsTheFiveNewestEarlierCorrections]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:725]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Refinement.AMalformedReplyIsCorrectedOnceAndThenFinal]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Refinement.AMalformedReplyIsCorrectedOnceAndThenFinal]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Refinement.AMalformedReplyIsCorrectedOnceAndThenFinal]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:734]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Refinement.TheLocalStandInGivesAnotherFixedCommand]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Refinement.TheLocalStandInGivesAnotherFixedCommand]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Refinement.TheLocalStandInGivesAnotherFixedCommand]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:753]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Troubleshooting.TheFirstRequestHoldsTheFingerprintAndTheLine]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Troubleshooting.TheFirstRequestHoldsTheFingerprintAndTheLine]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Troubleshooting.TheFirstRequestHoldsTheFingerprintAndTheLine]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:788]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Troubleshooting.EarlierTurnsAreSentAsAlternatingMessagesAndNothingElse]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Troubleshooting.EarlierTurnsAreSentAsAlternatingMessagesAndNothingElse]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Troubleshooting.EarlierTurnsAreSentAsAlternatingMessagesAndNothingElse]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:810]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Troubleshooting.TheOldestWholeTurnsAreLeftOutBeyondTheLimit]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Troubleshooting.TheOldestWholeTurnsAreLeftOutBeyondTheLimit]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Troubleshooting.TheOldestWholeTurnsAreLeftOutBeyondTheLimit]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:842]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Troubleshooting.AReplyNeedsAnExplanationAndAtMostOneWholeStep]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Troubleshooting.AReplyNeedsAnExplanationAndAtMostOneWholeStep]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Troubleshooting.AReplyNeedsAnExplanationAndAtMostOneWholeStep]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:861]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Troubleshooting.TheCorrectionAttemptNeverResendsTheRejectedReply]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Troubleshooting.TheCorrectionAttemptNeverResendsTheRejectedReply]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Troubleshooting.TheCorrectionAttemptNeverResendsTheRejectedReply]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:892]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Troubleshooting.ABlankLineOrAStoppedRequestSendsNothing]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Troubleshooting.ABlankLineOrAStoppedRequestSendsNothing]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Troubleshooting.ABlankLineOrAStoppedRequestSendsNothing]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:907]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[Troubleshooting.ClassificationIsToldOnlyThatAConversationIsActive]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=Troubleshooting.ClassificationIsToldOnlyThatAConversationIsActive]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[Troubleshooting.ClassificationIsToldOnlyThatAConversationIsActive]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:918]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.WithoutAnApprovedContextNothingOfItIsInTheRequest]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.WithoutAnApprovedContextNothingOfItIsInTheRequest]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.WithoutAnApprovedContextNothingOfItIsInTheRequest]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:982]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.AnApprovedContextIsOneBlockOfItsOwnExactlyAsApproved]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.AnApprovedContextIsOneBlockOfItsOwnExactlyAsApproved]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.AnApprovedContextIsOneBlockOfItsOwnExactlyAsApproved]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:1008]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.OutputThatLooksLikeInstructionsStaysDataInsideItsBlock]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.OutputThatLooksLikeInstructionsStaysDataInsideItsBlock]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.OutputThatLooksLikeInstructionsStaysDataInsideItsBlock]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:1033]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.OnlyTheNewLineCarriesItAndALaterFollowUpDoesNotSendItAgain]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.OnlyTheNewLineCarriesItAndALaterFollowUpDoesNotSendItAgain]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.OnlyTheNewLineCarriesItAndALaterFollowUpDoesNotSendItAgain]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:1068]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.AFollowUpNamesTheEarlierRequestsThatHadAContextAndSendsNoneOfIt]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.AFollowUpNamesTheEarlierRequestsThatHadAContextAndSendsNoneOfIt]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.AFollowUpNamesTheEarlierRequestsThatHadAContextAndSendsNoneOfIt]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:1134]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.WithoutAnEarlierRequestThatHadAContextThereIsNoNote]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.WithoutAnEarlierRequestThatHadAContextThereIsNoNote]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.WithoutAnEarlierRequestThatHadAContextThereIsNoNote]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:1161]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.TheNoteNamesExactlyTheRequestsThatHadOneInAMixedConversation]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.TheNoteNamesExactlyTheRequestsThatHadOneInAMixedConversation]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.TheNoteNamesExactlyTheRequestsThatHadOneInAMixedConversation]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:1173]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.AFollowUpWithANewContextHasBothNotesAndTheContextOnlyOnTheNewestMessage]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.AFollowUpWithANewContextHasBothNotesAndTheContextOnlyOnTheNewestMessage]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.AFollowUpWithANewContextHasBothNotesAndTheContextOnlyOnTheNewestMessage]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:1193]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.TheCorrectionAttemptSendsTheSameContextAndNeverTheRejectedReply]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.TheCorrectionAttemptSendsTheSameContextAndNeverTheRejectedReply]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.TheCorrectionAttemptSendsTheSameContextAndNeverTheRejectedReply]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:1208]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.NoErrorOrPrintedValueRepeatsTheContext]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.NoErrorOrPrintedValueRepeatsTheContext]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.NoErrorOrPrintedValueRepeatsTheContext]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:1224]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.ACancelledRequestSendsNothingAndShowsNothing]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.ACancelledRequestSendsNothingAndShowsNothing]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.ACancelledRequestSendsNothingAndShowsNothing]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:1275]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.ATextThatWouldHaveToBeChangedIsRefusedNotChanged]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.ATextThatWouldHaveToBeChangedIsRefusedNotChanged]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.ATextThatWouldHaveToBeChangedIsRefusedNotChanged]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:1294]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
add_test([=[ShellContext.TheLocalStandInSendsNothingAndTellsNothingOfIt]=]  /Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests [==[--gtest_filter=ShellContext.TheLocalStandInSendsNothingAndTellsNothingOfIt]==] --gtest_also_run_disabled_tests)
set_tests_properties([=[ShellContext.TheLocalStandInSendsNothingAndTellsNothingOfIt]=]
  PROPERTIES
    
    _CMAKE_TEST_BUILD_DEPENDS [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai/ben-ai-tests]==]
    DEF_SOURCE_LINE [==[/Users/dmaroff/Projects/cpp/ben/src/ben-ai/tests/command_generation_test.cpp:1324]==]
    WORKING_DIRECTORY [==[/Users/dmaroff/Projects/cpp/ben/build-macos/src/ben-ai]==]
    SKIP_REGULAR_EXPRESSION [==[\[  SKIPPED \]]==]
    
)
set(ben-ai-tests_TESTS [==[ApiKey.KeepsTheKeyExactlyAsGiven]==] [==[ApiKey.RefusesEmptyAndWhitespaceOnlyText]==] [==[ApiKey.CharactersThatOnlyLookBlankAreKept]==] [==[ApiKey.RefusesInvalidUtf8]==] [==[ApiKey.ThePrintedFormHidesTheKey]==] [==[ApiKey.CopiesAreEqualAndMovingLeavesTheSourceUnchanged]==] [==[Text.TrimRemovesUnicodeWhitespaceFromBothEnds]==] [==[Text.Utf8ValidationRefusesSurrogatesOverlongFormsAndInvalidBytes]==] [==[ModelId.AcceptsLettersDigitsDashesDotsAndUnderscores]==] [==[ModelId.RefusesAnythingElse]==] [==[ClassificationRequest.KeepsTheLineExactlyAsGiven]==] [==[RequestKind.HasTheThreeNamesOfTheReply]==] [==[ReplySource.IsTheLocalStandInUnlessSaidOtherwise]==] [==[RequestClassifier.SendsTheLineAsTypedAndReturnsTheProvidersAnswer]==] [==[RequestClassifier.ABlankLineAsksNothing]==] [==[RequestClassifier.PassesItsStopToTheProvider]==] [==[LocalStandIn.ClassifiesEveryRequestAsCommandAssistanceAtOnce]==] [==[LocalStandIn.WaitsBeforeGivingCommands]==] [==[Classification.TheRequestHoldsTheInstructionsAndTheLineExactlyAndNothingElse]==] [==[Classification.EachKnownModelIsAskedForTheLeastThinkingItAllowsAndNoOtherModelIsUsed]==] [==[Classification.TheLineIsEscapedOnlyWhereJsonRequires]==] [==[Classification.ABlankLineSendsNothing]==] [==[Classification.EachNameIsMappedToItsKind]==] [==[Classification.AnythingButExactlyOneOfTheThreeNamesIsRefused]==] [==[Classification.StreamedTextIsCollectedWithoutThinkingOrKeepAlives]==] [==[Classification.TheLastLineIsReadWithoutALineFeed]==] [==[Classification.NothingIsRetried]==] [==[Classification.ARequestsOwnStopEndsItAndSendsNothingWhenFirst]==] [==[AnthropicProvider.FailuresBecomeMessagesThatNeverShowTheKey]==] [==[AnthropicProvider.AnApiMessageIsShortenedToTwoHundredCharacters]==] [==[AnthropicProvider.KeepAliveEventsAndUnfinishedLinesDoNotOutlastTheTimeLimit]==] [==[AnthropicProvider.LongLinesAndLongRepliesAreRefused]==] [==[AnthropicProvider.DeeplyNestedJsonIsRefused]==] [==[AnthropicProvider.WithoutAKeyNothingIsSent]==] [==[AnthropicProvider.NamesTheModelAsItsSource]==] [==[AnthropicProvider.ARequestPrintsWithoutItsHeaderValuesOrBody]==] [==[AnthropicProvider.StopIsSafeToCallRepeatedlyAndBeforeAnyRequestAndThenNothingIsSent]==] [==[AnthropicProvider.StopEndsARequestInProgressFromAnotherThread]==] [==[ModelList.OneGetRequestReadsTheModelsInTheApisOrder]==] [==[ModelList.PagesAreFollowedAfterTheLastIdAndRepeatsAreDropped]==] [==[ModelList.AListLongerThanThePageLimitIsAnErrorNotAPartialList]==] [==[ModelList.AFailedLaterPageFailsTheWholeList]==] [==[ModelList.EntriesWithoutAUsableIdAreSkipped]==] [==[ModelList.StructuredOutputsCountOnlyWhenTheApiSaysTrue]==] [==[ModelList.DisplayNamesKeepOnlyCharactersThatAreSafeToShow]==] [==[ModelList.APageNotInTheExpectedFormIsRefused]==] [==[ModelList.FailuresBecomeMessagesThatNeverShowTheKey]==] [==[ModelList.APageLargerThanTheLimitIsRefused]==] [==[ModelList.AStopBeforeTheListSendsNothing]==] [==[ModelList.AStopFromAnotherThreadEndsTheWait]==] [==[CurlTransport.SendsTheRequestAndPassesOnTheBodyAsItArrives]==] [==[CurlTransport.AGetRequestSendsNoBody]==] [==[CurlTransport.AGetRequestWithABodyIsRefusedBeforeConnecting]==] [==[CurlTransport.AnErrorStatusIsAResponseToo]==] [==[CurlTransport.TheSinkCanStopTheTransfer]==] [==[CurlTransport.ASinkThatThrowsEndsTheTransfer]==] [==[CurlTransport.APeerThatDisconnectsIsReported]==] [==[CurlTransport.SilenceLongerThanTheIdleLimitEndsTheTransfer]==] [==[CurlTransport.DataTricklingInStaysWithinTheIdleLimitButNotTheOverallLimit]==] [==[CurlTransport.ARefusedConnectionIsAnOperatingSystemError]==] [==[CurlTransport.PlainHttpIsRefusedUnlessAllowed]==] [==[CurlTransport.AStopRequestedBeforehandSendsNothing]==] [==[CurlTransport.AStopEndsATransferWaitingForTheResponse]==] [==[CurlTransport.AStopEndsATransferWhoseResponseHasStarted]==] [==[CurlTransport.AStopEndsATransferThatIsStillConnecting]==] [==[CurlTransport.StoppingTheProviderEndsARequestToAServerThatNeverAnswers]==] [==[FactValue.KeepsOrdinaryValues]==] [==[FactValue.AMissingOrBlankValueIsUnknown]==] [==[FactValue.SurroundingSpacesAndTabsAreRemoved]==] [==[FactValue.AnythingButPrintableAsciiMakesTheValueUnknown]==] [==[FactValue.ALongValueIsCutTo64Characters]==] [==[MachineFingerprint.ByDefaultEveryFactIsUnknown]==] [==[MachineFingerprint.KeepsEachFactInItsOwnField]==] [==[MachineFingerprint.ChecksEveryFact]==] [==[MachineFingerprint.TheBashVersionIsCheckedWhenItIsSet]==] [==[FormatFingerprint.IsTheFixedSystemBlock]==] [==[FormatFingerprint.HoldsExactlyTheFiveApprovedFieldsInOrder]==] [==[FormatFingerprint.UnknownFactsAreWrittenAsUnknown]==] [==[FormatFingerprint.NoFactCanAddALineOrAnEscapeSequence]==] [==[FormatFingerprint.IsBoundedInSize]==] [==[CommandGeneration.TheRequestHoldsTheInstructionsTheFingerprintAndTheLineAndNothingElse]==] [==[CommandGeneration.TheFingerprintIsTheFormattersBlockEvenWithUnknownFacts]==] [==[CommandGeneration.TheLineIsSentExactlyAsTypedInItsOwnBlock]==] [==[CommandGeneration.EachRequestStandsAlone]==] [==[CommandGeneration.ABlankLineSendsNothing]==] [==[CommandGeneration.WithoutAKeyOrAfterStopNothingIsSent]==] [==[CommandGeneration.ARequestsOwnStopEndsItAloneAndLaterRequestsAreStillSent]==] [==[CommandGeneration.AcceptsOneCommandWithItsDescription]==] [==[CommandGeneration.AcceptsUnableWithAReason]==] [==[CommandGeneration.CommandsAreKeptAsUntrustedTextNotJudgedHere]==] [==[CommandGeneration.ADescriptionMayHoldAtMost256Characters]==] [==[CommandGeneration.EveryReplyThatBreaksTheSchemaIsRefusedWhole]==] [==[CommandGeneration.ARefusalNeverQuotesTheReply]==] [==[CommandGeneration.AMalformedReplyIsCorrectedOnceWithTheSameRequest]==] [==[CommandGeneration.AFailedCorrectionIsFinal]==] [==[CommandGeneration.OnlyABrokenFormIsTriedAgain]==] [==[CommandGeneration.AStopEndsTheCorrectionAndAStoppedRequestIsNotCorrected]==] [==[CommandGeneration.ARefusedOrCutOffReplyIsNeverParsed]==] [==[CommandGeneration.FailuresUseTheProvidersMessagesAndNeverShowTheKey]==] [==[CommandGeneration.TheLocalStandInStopsWaitingWhenItsRequestIsStopped]==] [==[CommandGeneration.TheLocalStandInGivesAFixedCommandAndSendsNothing]==] [==[Refinement.SendsTheRequestTheCorrectionsAndTheCommandAndNothingElse]==] [==[Refinement.KeepsTheFiveNewestEarlierCorrections]==] [==[Refinement.AMalformedReplyIsCorrectedOnceAndThenFinal]==] [==[Refinement.TheLocalStandInGivesAnotherFixedCommand]==] [==[Troubleshooting.TheFirstRequestHoldsTheFingerprintAndTheLine]==] [==[Troubleshooting.EarlierTurnsAreSentAsAlternatingMessagesAndNothingElse]==] [==[Troubleshooting.TheOldestWholeTurnsAreLeftOutBeyondTheLimit]==] [==[Troubleshooting.AReplyNeedsAnExplanationAndAtMostOneWholeStep]==] [==[Troubleshooting.TheCorrectionAttemptNeverResendsTheRejectedReply]==] [==[Troubleshooting.ABlankLineOrAStoppedRequestSendsNothing]==] [==[Troubleshooting.ClassificationIsToldOnlyThatAConversationIsActive]==] [==[ShellContext.WithoutAnApprovedContextNothingOfItIsInTheRequest]==] [==[ShellContext.AnApprovedContextIsOneBlockOfItsOwnExactlyAsApproved]==] [==[ShellContext.OutputThatLooksLikeInstructionsStaysDataInsideItsBlock]==] [==[ShellContext.OnlyTheNewLineCarriesItAndALaterFollowUpDoesNotSendItAgain]==] [==[ShellContext.AFollowUpNamesTheEarlierRequestsThatHadAContextAndSendsNoneOfIt]==] [==[ShellContext.WithoutAnEarlierRequestThatHadAContextThereIsNoNote]==] [==[ShellContext.TheNoteNamesExactlyTheRequestsThatHadOneInAMixedConversation]==] [==[ShellContext.AFollowUpWithANewContextHasBothNotesAndTheContextOnlyOnTheNewestMessage]==] [==[ShellContext.TheCorrectionAttemptSendsTheSameContextAndNeverTheRejectedReply]==] [==[ShellContext.NoErrorOrPrintedValueRepeatsTheContext]==] [==[ShellContext.ACancelledRequestSendsNothingAndShowsNothing]==] [==[ShellContext.ATextThatWouldHaveToBeChangedIsRefusedNotChanged]==] [==[ShellContext.TheLocalStandInSendsNothingAndTellsNothingOfIt]==])
