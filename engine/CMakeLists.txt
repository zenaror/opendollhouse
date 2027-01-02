# Source inventory follows the pinned Sims3DS Makefile.port engine and app groups.
set(ODH_ENGINE_SOURCE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/odh-engine/src")
set(ODH_ENGINE_SOURCES
  odh-engine/src/files/FAR1/FAR1Archive.cpp
  odh-engine/src/files/FAR3/Decompresser.cpp
  odh-engine/src/files/FAR3/FAR3Archive.cpp
  odh-engine/src/files/FilePool.cpp
  odh-engine/src/files/HIT/EVT.cpp
  odh-engine/src/files/HIT/FSC.cpp
  odh-engine/src/files/HIT/HITFile.cpp
  odh-engine/src/files/HIT/HSM.cpp
  odh-engine/src/files/HIT/Hitlist.cpp
  odh-engine/src/files/HIT/Hot.cpp
  odh-engine/src/files/HIT/Patch.cpp
  odh-engine/src/files/HIT/TLO.cpp
  odh-engine/src/files/HIT/Track.cpp
  odh-engine/src/files/Hash.cpp
  odh-engine/src/files/SafeFile.cpp
  odh-engine/src/files/Tuning.cpp
  odh-engine/src/files/UTK/UTKFile2.cpp
  odh-engine/src/files/XA/XAFile.cpp
  odh-engine/src/files/formats/iff/IffFieldEncode.cpp
  odh-engine/src/files/formats/iff/IffFieldEncodeWriter.cpp
  odh-engine/src/files/formats/iff/IffFile.cpp
  odh-engine/src/files/formats/iff/IffRawFile.cpp
  odh-engine/src/files/formats/iff/PIFFRegistry.cpp
  odh-engine/src/files/formats/iff/chunks/ARRY.cpp
  odh-engine/src/files/formats/iff/chunks/ARRYWriter.cpp
  odh-engine/src/files/formats/iff/chunks/BCON.cpp
  odh-engine/src/files/formats/iff/chunks/BHAV.cpp
  odh-engine/src/files/formats/iff/chunks/BMP.cpp
  odh-engine/src/files/formats/iff/chunks/CARR.cpp
  odh-engine/src/files/formats/iff/chunks/DGRP.cpp
  odh-engine/src/files/formats/iff/chunks/FAMI.cpp
  odh-engine/src/files/formats/iff/chunks/FWAV.cpp
  odh-engine/src/files/formats/iff/chunks/GLOB.cpp
  odh-engine/src/files/formats/iff/chunks/HOUS.cpp
  odh-engine/src/files/formats/iff/chunks/NBRS.cpp
  odh-engine/src/files/formats/iff/chunks/NGBH.cpp
  odh-engine/src/files/formats/iff/chunks/OBJD.cpp
  odh-engine/src/files/formats/iff/chunks/OBJM.cpp
  odh-engine/src/files/formats/iff/chunks/OBJMWriter.cpp
  odh-engine/src/files/formats/iff/chunks/OBJT.cpp
  odh-engine/src/files/formats/iff/chunks/OBJf.cpp
  odh-engine/src/files/formats/iff/chunks/PALT.cpp
  odh-engine/src/files/formats/iff/chunks/PIFF.cpp
  odh-engine/src/files/formats/iff/chunks/SIMI.cpp
  odh-engine/src/files/formats/iff/chunks/SLOT.cpp
  odh-engine/src/files/formats/iff/chunks/SPR.cpp
  odh-engine/src/files/formats/iff/chunks/SPR2.cpp
  odh-engine/src/files/formats/iff/chunks/SPR2FrameEncoder.cpp
  odh-engine/src/files/formats/iff/chunks/STR.cpp
  odh-engine/src/files/formats/iff/chunks/THMB.cpp
  odh-engine/src/files/formats/iff/chunks/TPRP.cpp
  odh-engine/src/files/formats/iff/chunks/TTAB.cpp
  odh-engine/src/files/formats/iff/chunks/TTAT.cpp
  odh-engine/src/files/formats/iff/chunks/WALm.cpp
  odh-engine/src/files/formats/otf/OTFFile.cpp
  odh-engine/src/simantics/VM.cpp
  odh-engine/src/simantics/VMAI.cpp
  odh-engine/src/simantics/VMArchitecture.cpp
  odh-engine/src/simantics/VMContext.cpp
  odh-engine/src/simantics/VMEnvironmentGeometry.cpp
  odh-engine/src/simantics/VMRoofGeometry.cpp
  odh-engine/src/simantics/engine/Routing/VMRectRouter.cpp
  odh-engine/src/simantics/engine/TSOGlobalLink/VMTSOGlobalLinkStub.cpp
  odh-engine/src/simantics/engine/VMActionCallback.cpp
  odh-engine/src/simantics/engine/VMAmbientSound.cpp
  odh-engine/src/simantics/engine/VMChangeActionString.cpp
  odh-engine/src/simantics/engine/VMDialogHandler.cpp
  odh-engine/src/simantics/engine/VMMemory.cpp
  odh-engine/src/simantics/engine/VMMotiveDecay.cpp
  odh-engine/src/simantics/engine/VMQueuedAction.cpp
  odh-engine/src/simantics/engine/VMRoutingFrame.cpp
  odh-engine/src/simantics/engine/VMSimanticsException.cpp
  odh-engine/src/simantics/engine/VMSlotParser.cpp
  odh-engine/src/simantics/engine/VMStackFrame.cpp
  odh-engine/src/simantics/engine/VMSuitProvider.cpp
  odh-engine/src/simantics/engine/VMTS1Hierarchy.cpp
  odh-engine/src/simantics/engine/VMTS1HierarchyState.cpp
  odh-engine/src/simantics/engine/VMTS1MotiveDecay.cpp
  odh-engine/src/simantics/engine/VMTS1Neighbourhood.cpp
  odh-engine/src/simantics/engine/VMTS1Outfits.cpp
  odh-engine/src/simantics/engine/VMTS1Travel.cpp
  odh-engine/src/simantics/engine/VMThread.cpp
  odh-engine/src/simantics/engine/TS1SlotMetadata.cpp
  odh-engine/src/simantics/engine/TS1SlotGeometry.cpp
  odh-engine/src/simantics/engine/Routing/VMTS1RoutePath.cpp
  odh-engine/src/simantics/engine/Routing/VMTS1RouteGraph.cpp
  odh-engine/src/simantics/engine/Routing/VMTS1RouteScene.cpp
  odh-engine/src/simantics/engine/Routing/VMTS1RouteWorld.cpp
  odh-engine/src/simantics/engine/translator/VMTranslator.cpp
  odh-engine/src/simantics/entities/VMAvatar.cpp
  odh-engine/src/simantics/entities/VMAvatarBirth.cpp
  odh-engine/src/simantics/entities/VMAvatarLocomotion.cpp
  odh-engine/src/simantics/entities/VMAvatarCarry.cpp
  odh-engine/src/simantics/entities/VMAvatarReach.cpp
  odh-engine/src/simantics/entities/VMAvatarAnimationEvents.cpp
  odh-engine/src/simantics/entities/VMAvatarMotiveDecay.cpp
  odh-engine/src/simantics/entities/VMEntity.cpp
  odh-engine/src/simantics/entities/VMGameObject.cpp
  odh-engine/src/simantics/entities/VMMultitileGroup.cpp
  odh-engine/src/simantics/model/TSOPlatform/VMDefaultValidator.cpp
  odh-engine/src/simantics/model/TSOPlatform/VMTSOLotState.cpp
  odh-engine/src/simantics/model/TSOPlatform/VMTSOObjectState.cpp
  odh-engine/src/simantics/model/VMArchitectureTerrain.cpp
  odh-engine/src/simantics/model/VMBuildableAreaInfo.cpp
  odh-engine/src/simantics/model/VMMotiveChange.cpp
  odh-engine/src/simantics/model/VMObjectQueries.cpp
  odh-engine/src/simantics/model/VMRoomMap.cpp
  odh-engine/src/simantics/model/VMTS1Appearance.cpp
  odh-engine/src/simantics/model/VMTuningCache.cpp
  odh-engine/src/simantics/primitives/VMAnimateSim.cpp
  odh-engine/src/simantics/primitives/VMAnimateSimTS1.cpp
  odh-engine/src/simantics/primitives/VMBreakPoint.cpp
  odh-engine/src/simantics/primitives/VMChangeSuitOrAccessory.cpp
  odh-engine/src/simantics/primitives/VMCreateObjectInstance.cpp
  odh-engine/src/simantics/primitives/VMDialogGlobalStrings.cpp
  odh-engine/src/simantics/primitives/VMDialogPrivateStrings.cpp
  odh-engine/src/simantics/primitives/VMDialogSemiGlobalStrings.cpp
  odh-engine/src/simantics/primitives/VMDrop.cpp
  odh-engine/src/simantics/primitives/VMDropOnto.cpp
  odh-engine/src/simantics/primitives/VMExpression.cpp
  odh-engine/src/simantics/primitives/VMFindBestAction.cpp
  odh-engine/src/simantics/primitives/VMFindBestObjectForFunction.cpp
  odh-engine/src/simantics/primitives/VMFindLocationFor.cpp
  odh-engine/src/simantics/primitives/VMGenericTS1Call.cpp
  odh-engine/src/simantics/primitives/VMGenericTSOCall.cpp
  odh-engine/src/simantics/primitives/VMGetDirectionTo.cpp
  odh-engine/src/simantics/primitives/VMGetDistanceTo.cpp
  odh-engine/src/simantics/primitives/VMGetTerrainInfo.cpp
  odh-engine/src/simantics/primitives/VMGosubFoundAction.cpp
  odh-engine/src/simantics/primitives/VMGotoRelativePosition.cpp
  odh-engine/src/simantics/primitives/VMGotoRoutingSlot.cpp
  odh-engine/src/simantics/primitives/VMGrab.cpp
  odh-engine/src/simantics/primitives/VMIdleForInput.cpp
  odh-engine/src/simantics/primitives/VMInventoryOperations.cpp
  odh-engine/src/simantics/primitives/VMInvokePlugin.cpp
  odh-engine/src/simantics/primitives/VMLookTowards.cpp
  odh-engine/src/simantics/primitives/VMNotifyOutOfIdle.cpp
  odh-engine/src/simantics/primitives/VMOnlineJobsCall.cpp
  odh-engine/src/simantics/primitives/VMPlaySound.cpp
  odh-engine/src/simantics/primitives/VMPrimitiveTable.cpp
  odh-engine/src/simantics/primitives/VMPushInteraction.cpp
  odh-engine/src/simantics/primitives/VMRandomNumber.cpp
  odh-engine/src/simantics/primitives/VMReach.cpp
  odh-engine/src/simantics/primitives/VMRefresh.cpp
  odh-engine/src/simantics/primitives/VMRelationship.cpp
  odh-engine/src/simantics/primitives/VMRemoveObjectInstance.cpp
  odh-engine/src/simantics/primitives/VMRunFunctionalTree.cpp
  odh-engine/src/simantics/primitives/VMRunTreeByName.cpp
  odh-engine/src/simantics/primitives/VMSetBalloonHeadline.cpp
  odh-engine/src/simantics/primitives/VMSetMotiveChange.cpp
  odh-engine/src/simantics/primitives/VMSetToNext.cpp
  odh-engine/src/simantics/primitives/VMSleep.cpp
  odh-engine/src/simantics/primitives/VMSnap.cpp
  odh-engine/src/simantics/primitives/VMSpecialEffect.cpp
  odh-engine/src/simantics/primitives/VMStopAllSounds.cpp
  odh-engine/src/simantics/primitives/VMSysLog.cpp
  odh-engine/src/simantics/primitives/VMTS1Budget.cpp
  odh-engine/src/simantics/primitives/VMTS1InventoryOperations.cpp
  odh-engine/src/simantics/primitives/VMTS1MakeNewCharacter.cpp
  odh-engine/src/simantics/primitives/VMTS1MiscPrimitives.cpp
  odh-engine/src/simantics/primitives/VMTS1Primitives.cpp
  odh-engine/src/simantics/primitives/VMTestObjectType.cpp
  odh-engine/src/simantics/primitives/VMTestSimInteractingWith.cpp
  odh-engine/src/simantics/primitives/VMTransferFunds.cpp
  odh-engine/src/simantics/utils/VMArchitectureTools.cpp
  odh-engine/src/simantics/utils/VMTS1FamilyLoader.cpp
  odh-engine/src/simantics/utils/VMTS1LotSaver.cpp
  odh-engine/src/simantics/utils/VMTS1InteractionCheckpoint.cpp
  odh-engine/src/simantics/utils/VMWorldActivator.cpp
  odh-engine/src/content/Audio.cpp
  odh-engine/src/content/ContentManager.cpp
  odh-engine/src/content/TS1CharacterFiles.cpp
  odh-engine/src/content/TS1Clothing.cpp
  odh-engine/src/content/TS1ExpansionContent.cpp
  odh-engine/src/content/TS1FamilyImport.cpp
  odh-engine/src/content/TS1JobProvider.cpp
  odh-engine/src/content/TS1NeighbourProvider.cpp
  odh-engine/src/content/TS1NeighbourhoodWriter.cpp
  odh-engine/src/content/TS1SimDesc.cpp
  odh-engine/src/content/TS1SkinCatalog.cpp
  odh-engine/src/content/WorldFloorProvider.cpp
  odh-engine/src/content/WorldRoofProvider.cpp
  odh-engine/src/content/WorldWallProvider.cpp
  odh-engine/src/world/World.cpp
  odh-engine/src/world/World2D.cpp
  odh-engine/src/world/PortableScene.cpp
  odh-engine/src/world/WorldState.cpp
  odh-engine/src/world/components/FloorComponent.cpp
  odh-engine/src/world/components/ObjectComponent.cpp
  odh-engine/src/world/components/RoofComponent.cpp
  odh-engine/src/world/components/TerrainComponent.cpp
  odh-engine/src/world/components/WallComponent.cpp
  odh-engine/src/world/model/Blueprint.cpp
  odh-engine/src/world/utils/DGRPRenderer.cpp
  odh-engine/src/world/utils/TextureGenerator.cpp
  odh-engine/src/world/utils/TriangleRaster.cpp
  odh-engine/src/world/utils/_2DWorldBatch.cpp
  odh-engine/src/vitaboy/Animation.cpp
  odh-engine/src/vitaboy/Animator.cpp
  odh-engine/src/vitaboy/Appearance.cpp
  odh-engine/src/vitaboy/Avatar.cpp
  odh-engine/src/vitaboy/AvatarRenderer.cpp
  odh-engine/src/vitaboy/BCF.cpp
  odh-engine/src/vitaboy/BCFReadProxy.cpp
  odh-engine/src/vitaboy/CFP.cpp
  odh-engine/src/vitaboy/HandGroup.cpp
  odh-engine/src/vitaboy/Mesh.cpp
  odh-engine/src/vitaboy/Outfit.cpp
  odh-engine/src/vitaboy/SimAvatar.cpp
  odh-engine/src/vitaboy/Skeleton.cpp
  odh-engine/src/vitaboy/Texture.cpp
  odh-engine/src/vitaboy/content/TS1AvatarProvider.cpp
  odh-engine/src/common/TS1/TS1Curve.cpp
  odh-engine/src/common/TS1/TS1RoofGeometry.cpp
  odh-engine/src/common/TS1/TS1LotPictures.cpp
  odh-engine/src/hit/AmbiencePlayer.cpp
  odh-engine/src/hit/FSCPlayer.cpp
  odh-engine/src/hit/HITInterpreter.cpp
  odh-engine/src/hit/HITTVOn.cpp
  odh-engine/src/hit/HITThread.cpp
  odh-engine/src/hit/HITVM.cpp
  odh-engine/src/audio/AudioBackend.cpp
  odh-engine/src/audio/AudioMixer.cpp
  odh-engine/src/audio/GameAudio.cpp
  odh-engine/src/audio/Mp3Stream.cpp
  odh-engine/src/audio/WavFile.cpp
  odh-engine/src/app/App.cpp
  odh-engine/src/app/Canvas.cpp
  odh-engine/src/app/DesktopHUD.cpp
  odh-engine/src/app/Font.cpp
  odh-engine/src/app/LotScreen.cpp
  odh-engine/src/app/LotSession.cpp
  odh-engine/src/app/PieMenu.cpp
  odh-engine/src/app/UIStrings.cpp
  odh-engine/src/app/WorldPicking.cpp
  odh-engine/src/app/build/UIBuildMode.cpp
  odh-engine/src/app/build/UIFloorPainter.cpp
  odh-engine/src/app/build/UITerrainTools.cpp
  odh-engine/src/app/build/UIWallPainter.cpp
  odh-engine/src/app/build/UIWallPlacer.cpp
  odh-engine/src/app/buy/UIBuyMode.cpp
  odh-engine/src/app/buy/UICatalog.cpp
  odh-engine/src/app/buy/OriginalCatalogObjects.cpp
  odh-engine/src/app/buy/OriginalCatalogPatterns.cpp
  odh-engine/src/app/buy/UIObjectHolder.cpp
  odh-engine/src/app/cas/CASArt.cpp
  odh-engine/src/app/cas/CASFamilyWriter.cpp
  odh-engine/src/app/cas/CASScreen.cpp
  odh-engine/src/app/cas/DesktopCAS.cpp
  odh-engine/src/app/cas/CASSimPreview.cpp
  odh-engine/src/app/cas/CASTextInput.cpp
  odh-engine/src/app/front/AppFlow.cpp
  odh-engine/src/app/front/CASBridge.cpp
  odh-engine/src/app/front/FamilyPicker.cpp
  odh-engine/src/app/front/FrontAudio.cpp
  odh-engine/src/app/front/FrontEnd.cpp
  odh-engine/src/app/front/FrontStrings.cpp
  odh-engine/src/app/front/FrontUI.cpp
  odh-engine/src/app/front/GameOptions.cpp
  odh-engine/src/app/front/IntroScreen.cpp
  odh-engine/src/app/front/LotSave.cpp
  odh-engine/src/app/front/NeighbourhoodScreen.cpp
  odh-engine/src/app/front/NhoodModel.cpp
  odh-engine/src/app/front/ResGraphics.cpp
  odh-engine/src/app/front/SaveOverlay.cpp
  odh-engine/src/app/front/SimDialogView.cpp
  odh-engine/src/app/front/CompactText.cpp
  odh-engine/src/app/front/EmojiText.cpp
  odh-engine/src/app/front/UTF8Grapheme.cpp
  odh-engine/src/app/front/ComplexText.cpp
  odh-engine/src/app/front/PortableHarfBuzz.cpp
  odh-engine/src/app/front/ThaiLineBreaks.cpp
  odh-engine/src/common/PortableBidiLibrary.c
  odh-engine/src/app/front/Spellbook.cpp
  odh-engine/src/app/front/TS1Font.cpp
  odh-engine/src/app/front/UserDataSetup.cpp
  odh-engine/src/app/live/UIHeadlineRenderer.cpp
  odh-engine/src/app/live/UILiveMode.cpp
  odh-engine/src/app/live/UIMotiveDisplay.cpp
  odh-engine/src/app/ui/GameText.cpp
  odh-engine/src/app/ui/UICheatConsole.cpp
  odh-engine/src/app/ui/UIGraphics.cpp
  odh-engine/src/app/ui/UIOptionsPanel.cpp
  odh-engine/src/app/ui/UIUCP.cpp
)

add_subdirectory(original-ui)
find_package(ZLIB REQUIRED)
add_library(odh_engine STATIC ${ODH_ENGINE_SOURCES})
# Original simulation arithmetic has individual binary32 rounding steps. Keep
# these consumers independent of platform FMA or relaxed floating-point flags.
set(ODH_ORIGINAL_ARITHMETIC_SOURCES
  odh-engine/src/simantics/primitives/VMReach.cpp
  odh-engine/src/simantics/entities/VMAvatarReach.cpp
  odh-engine/src/vitaboy/Animator.cpp
  odh-engine/src/common/TS1/TS1Curve.cpp
  odh-engine/src/simantics/primitives/VMFindBestAction.cpp
  odh-engine/src/simantics/engine/TS1SlotMetadata.cpp
  odh-engine/src/simantics/engine/TS1SlotGeometry.cpp
  odh-engine/src/simantics/engine/VMSlotParser.cpp
  odh-engine/src/simantics/engine/Routing/VMTS1RouteGraph.cpp
  odh-engine/src/simantics/engine/VMRoutingFrame.cpp
  odh-engine/src/simantics/entities/VMAvatar.cpp
  odh-engine/src/simantics/entities/VMAvatarBirth.cpp
  odh-engine/src/simantics/entities/VMAvatarLocomotion.cpp
  odh-engine/src/simantics/engine/Routing/VMTS1RouteWorld.cpp
  odh-engine/src/simantics/primitives/VMLookTowards.cpp
  tests/original_autonomy_contract.cpp
  tests/ts1_slot_geometry_contract.cpp
  tests/ts1_quaternion_blend.cpp
  tests/ts1_quaternion_render.cpp
  tests/ts1_locomotion_contract.cpp
  tests/ts1_original_route_graph_contract.cpp
  tests/ts1_motion_request_contract.cpp
  tests/ts1_authored_slot_consumer_contract.cpp)
if(MSVC)
  set_property(SOURCE ${ODH_ORIGINAL_ARITHMETIC_SOURCES} APPEND PROPERTY
    COMPILE_OPTIONS /fp:strict)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  set_property(SOURCE ${ODH_ORIGINAL_ARITHMETIC_SOURCES} APPEND PROPERTY
    COMPILE_OPTIONS -fno-fast-math -ffp-contract=off)
endif()
target_include_directories(odh_engine PUBLIC "${ODH_ENGINE_SOURCE_ROOT}")
# Reuse portable presentation services without an old VM dependency.
target_sources(odh_engine PRIVATE odh-engine/src/app/ui/OriginalPCUI.cpp
  odh-engine/src/app/ui/DialogObjectPicture.cpp
  odh-engine/src/world/utils/TS1LightMap.cpp
  odh-engine/src/world/utils/TS1TerrainRaster.cpp
  odh-engine/src/app/ui/LiveHousePanel.cpp
  odh-engine/src/app/ui/DesktopOptionsPanel.cpp
  odh-engine/src/app/ui/DesktopLivePanels.cpp
  odh-engine/src/app/ui/DesktopExpansionPanels.cpp
  odh-engine/src/app/ui/DesktopExpansionSelection.cpp
  odh-engine/src/app/ui/DesktopExpansionPanelsRender.cpp
  odh-engine/src/app/ui/OriginalTextBackend.cpp
  odh-engine/src/app/ui/OriginalPhonebook.cpp
  odh-engine/src/app/ui/OriginalTextEncoding.cpp
  odh-engine/src/app/ui/OriginalSelectedCrystal.cpp)
target_include_directories(odh_engine PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../include"
  "${ODH_ENGINE_SOURCE_ROOT}/third_party/sheenbidi/Headers")
target_compile_features(odh_engine PUBLIC cxx_std_17)
target_compile_definitions(odh_engine PUBLIC ST_FILES_REAL)
target_link_libraries(odh_engine PUBLIC ZLIB::ZLIB odh_original_ui)
target_sources(odh_engine PRIVATE odh-engine/src/content/TS1CareerDialog.cpp
  "${CMAKE_CURRENT_SOURCE_DIR}/../src/property_architecture_value.cpp")
set_target_properties(odh_engine PROPERTIES CXX_EXTENSIONS OFF)

# Distributions of the application must carry the incorporated source notices.
install(FILES odh-engine/LICENSE odh-engine/CREDITS.md
  DESTINATION share/licenses/OpenDollhouse/Sims3DS)
install(DIRECTORY odh-engine/LICENSES/
  DESTINATION share/licenses/OpenDollhouse/Sims3DS)
install(FILES odh-engine/src/third_party/minimp3/LICENSE
  DESTINATION share/licenses/OpenDollhouse/minimp3)

if(ODH_SANITIZERS)
  if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    message(FATAL_ERROR "ODH_SANITIZERS requires GCC or Clang")
  endif()
  # PUBLIC instruments the desktop consumer and propagates the runtime link
  # options from this static library to the final executable.
  target_compile_options(odh_engine PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
  target_link_options(odh_engine PUBLIC -fsanitize=address,undefined)
endif()

# Prepare portable game indexes on a computer before copying them to a card.
if(NOT CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_NAME MATCHES "^(Linux|Darwin|Windows)$")
  add_executable(odh-prepare-cache EXCLUDE_FROM_ALL odh-engine/src/tools/simcache.cpp)
  target_link_libraries(odh-prepare-cache PRIVATE odh_engine)
endif()

option(ODH_BUILD_DESKTOP "Build the single-screen desktop application" ON)
if(ODH_BUILD_DESKTOP)
  add_subdirectory(platform/desktop)
endif()

if(BUILD_TESTING)
  add_executable(odh-handheld-lot-scene tests/handheld_lot_scene.cpp)
  target_link_libraries(odh-handheld-lot-scene PRIVATE odh_engine)
  add_test(NAME handheld-lot-scene COMMAND odh-handheld-lot-scene)

  add_executable(odh-vita-mono-xa tests/vita_mono_xa.cpp)
  target_link_libraries(odh-vita-mono-xa PRIVATE odh_engine)
  add_test(NAME vita-mono-xa COMMAND odh-vita-mono-xa)

  option(ODH_VITA_XA_PREVIEW "Exercise Vita one-shot audio in a separate Linux test build" OFF)
  if(ODH_VITA_XA_PREVIEW AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT CMAKE_CROSSCOMPILING)
    target_compile_definitions(odh_engine PUBLIC ODH_VITA_XA_PREVIEW)
    add_executable(odh-vita-xa-cache tests/vita_xa_cache.cpp)
    target_link_libraries(odh-vita-xa-cache PRIVATE odh_engine)
    if(ODH_TS1_TEST_DATA)
      add_test(NAME vita-xa-cache COMMAND odh-vita-xa-cache "${ODH_TS1_TEST_DATA}")
    endif()
  endif()

  add_executable(odh-lot-positional-sound tests/lot_positional_sound.cpp)
  target_link_libraries(odh-lot-positional-sound PRIVATE odh_engine)
  add_test(NAME lot-positional-sound COMMAND odh-lot-positional-sound)

  add_executable(odh-handheld-language-contract tests/handheld_language.cpp)
  target_include_directories(odh-handheld-language-contract PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../include")
  target_link_libraries(odh-handheld-language-contract PRIVATE odh_engine)
  add_test(NAME handheld-language-contract COMMAND odh-handheld-language-contract "${CMAKE_CURRENT_BINARY_DIR}")
  add_executable(odh-portable-formats-contract ../tests/formats.cpp)
  target_link_libraries(odh-portable-formats-contract PRIVATE odh_original_ui)
  add_test(NAME portable-formats-contract COMMAND odh-portable-formats-contract)
  add_executable(odh-portable-resource-io-contract ../tests/resource_io.cpp)
  find_package(Threads REQUIRED)
  target_link_libraries(odh-portable-resource-io-contract PRIVATE odh_original_ui Threads::Threads)
  add_test(NAME portable-resource-io-contract COMMAND odh-portable-resource-io-contract)
  add_executable(odh-portable-session-log-contract tests/portable_session_log.cpp)
  target_link_libraries(odh-portable-session-log-contract PRIVATE odh_engine Threads::Threads)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_definitions(odh-portable-session-log-contract PRIVATE ODH_RECOVERY_TEST_WRAP_RENAME)
    target_link_options(odh-portable-session-log-contract PRIVATE -Wl,--wrap=rename)
    add_executable(odh-vita-stage-buffer-contract tests/vita_stage_buffer.cpp
      "${ODH_ENGINE_SOURCE_ROOT}/files/SafeFile.cpp")
    target_compile_definitions(odh-vita-stage-buffer-contract PRIVATE ODH_TEST_VITA_STAGE_BUFFER)
    target_link_libraries(odh-vita-stage-buffer-contract PRIVATE odh_engine Threads::Threads)
    target_link_options(odh-vita-stage-buffer-contract PRIVATE -Wl,--wrap=setvbuf -Wl,--wrap=fsync)
    add_test(NAME vita-stage-buffer-contract COMMAND odh-vita-stage-buffer-contract)
  endif()
  add_test(NAME portable-session-log-contract COMMAND odh-portable-session-log-contract "${CMAKE_CURRENT_BINARY_DIR}")
  add_executable(odh-portable-ui-bitmap-exact ../tests/ui_bitmap_exact.cpp)
  target_link_libraries(odh-portable-ui-bitmap-exact PRIVATE odh_original_ui)
  add_test(NAME portable-ui-bitmap-exact COMMAND odh-portable-ui-bitmap-exact)
  add_executable(odh-portable-pie-presentation-exact ../tests/original_pie_presentation_exact.cpp
    odh-engine/src/app/Canvas.cpp)
  target_include_directories(odh-portable-pie-presentation-exact PRIVATE odh-engine/src)
  target_link_libraries(odh-portable-pie-presentation-exact PRIVATE odh_original_ui)
  add_test(NAME portable-pie-presentation-exact COMMAND odh-portable-pie-presentation-exact)
  add_executable(odh-portable-original-presentation-exact ../tests/original_presentation.cpp)
  target_compile_definitions(odh-portable-original-presentation-exact PRIVATE ODH_PRESENTATION_GAME_FONT_BACKEND=1)
  target_link_libraries(odh-portable-original-presentation-exact PRIVATE odh_engine)
  add_test(NAME portable-original-presentation-exact COMMAND odh-portable-original-presentation-exact)
  # Asset-backed flow: callers supply disposable save/cache roots and game data.
  # Kept out of CTest/default builds because commercial fixtures are not shipped.
  add_executable(odh-classic-continuation-flow EXCLUDE_FROM_ALL tests/classic_continuation_flow.cpp)
  target_include_directories(odh-classic-continuation-flow PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
  target_link_libraries(odh-classic-continuation-flow PRIVATE odh_engine)
  add_executable(odh-dialog-checkpoint-flow EXCLUDE_FROM_ALL tests/dialog_checkpoint_flow.cpp)
  target_include_directories(odh-dialog-checkpoint-flow PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/..")
  target_link_libraries(odh-dialog-checkpoint-flow PRIVATE odh_engine)
  add_executable(odh-boot-caption-contract tests/boot_caption_contract.cpp)
  target_include_directories(odh-boot-caption-contract PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/odh-engine/src")
  target_link_libraries(odh-boot-caption-contract PRIVATE odh_engine)
  add_test(NAME boot-caption-contract COMMAND odh-boot-caption-contract)
  add_executable(odh-nbrs-wire-contract tests/nbrs_wire_contract.cpp)
  target_link_libraries(odh-nbrs-wire-contract PRIVATE odh_engine)
  add_test(NAME nbrs-wire-contract COMMAND odh-nbrs-wire-contract)
  add_executable(odh-ts1-offlot-presence-contract tests/ts1_offlot_presence_contract.cpp)
  target_link_libraries(odh-ts1-offlot-presence-contract PRIVATE odh_engine)
  add_test(NAME ts1-offlot-presence-contract COMMAND odh-ts1-offlot-presence-contract)
  add_executable(odh-self-snap-translation-contract tests/self_snap_translation_contract.cpp)
  target_link_libraries(odh-self-snap-translation-contract PRIVATE odh_engine)
  add_test(NAME self-snap-translation-contract COMMAND odh-self-snap-translation-contract)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    foreach(contract odh-classic-continuation-flow odh-dialog-checkpoint-flow odh-nbrs-wire-contract odh-ts1-offlot-presence-contract odh-self-snap-translation-contract)
      target_compile_options(${contract} PRIVATE -g0)
      target_link_options(${contract} PRIVATE -Wl,--strip-debug)
    endforeach()
  endif()
  add_executable(odh-neighborhood-hover-contract ../tests/neighborhood_hover_contract.cpp)
  target_link_libraries(odh-neighborhood-hover-contract PRIVATE odh_original_ui)
  add_test(NAME neighborhood-hover-contract COMMAND odh-neighborhood-hover-contract)
  add_executable(odh-neighborhood-recovery-contract ../tests/neighborhood_recovery_contract.cpp)
  target_link_libraries(odh-neighborhood-recovery-contract PRIVATE odh_original_ui)
  add_test(NAME neighborhood-recovery-contract COMMAND odh-neighborhood-recovery-contract)
  add_executable(odh-original-win-button tests/original_win_button.cpp)
  target_link_libraries(odh-original-win-button PRIVATE odh_original_ui)
  add_test(NAME original-win-button COMMAND odh-original-win-button)
  add_executable(odh-original-needs-panel ../tests/linux_motive_panel.cpp)
  target_link_libraries(odh-original-needs-panel PRIVATE odh_original_ui)
  add_test(NAME original-needs-panel COMMAND odh-original-needs-panel)
  add_executable(odh-original-live-help ../tests/original_live_help.cpp)
  target_link_libraries(odh-original-live-help PRIVATE odh_original_ui)
  add_test(NAME original-live-help COMMAND odh-original-live-help)
  add_executable(odh-original-queue-presentation tests/original_queue_presentation.cpp)
  target_link_libraries(odh-original-queue-presentation PRIVATE odh_original_ui)
  add_test(NAME original-queue-presentation COMMAND odh-original-queue-presentation)
  add_executable(odh-original-money-headline tests/original_money_headline.cpp)
  target_link_libraries(odh-original-money-headline PRIVATE odh_engine)
  add_test(NAME original-money-headline COMMAND odh-original-money-headline)
  add_executable(odh-original-clock-format tests/original_clock_format.cpp)
  target_compile_features(odh-original-clock-format PRIVATE cxx_std_17)
  target_include_directories(odh-original-clock-format PRIVATE odh-engine/src)
  add_test(NAME original-clock-format COMMAND odh-original-clock-format)
  add_executable(odh-arry-literal-bounds tests/arry_literal_bounds.cpp
    odh-engine/src/files/formats/iff/chunks/ARRY.cpp)
  target_compile_features(odh-arry-literal-bounds PRIVATE cxx_std_17)
  target_include_directories(odh-arry-literal-bounds PRIVATE odh-engine/src)
  add_test(NAME arry-literal-bounds COMMAND odh-arry-literal-bounds)
  add_executable(odh-room-map-updates tests/room_map_updates.cpp)
  target_link_libraries(odh-room-map-updates PRIVATE odh_engine)
  add_test(NAME room-map-updates COMMAND odh-room-map-updates)
  add_executable(odh-object-room-lighting tests/object_room_lighting.cpp)
  target_link_libraries(odh-object-room-lighting PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-object-room-lighting PRIVATE -g0)
    target_link_options(odh-object-room-lighting PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME object-room-lighting COMMAND odh-object-room-lighting)
  add_executable(odh-cache-light-composition tests/cache_light_composition.cpp)
  target_link_libraries(odh-cache-light-composition PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-cache-light-composition PRIVATE -g0)
    target_link_options(odh-cache-light-composition PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME cache-light-composition COMMAND odh-cache-light-composition)
  add_executable(odh-visual-lighting tests/visual_lighting.cpp)
  target_link_libraries(odh-visual-lighting PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-visual-lighting PRIVATE -g0)
    target_link_options(odh-visual-lighting PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME visual-lighting COMMAND odh-visual-lighting)
  foreach(lighting_test spatial-lighting spatial-light-render desktop-family-friends terrain-lighting terrain-raster roof-lighting roof-geometry roof-sampling lot-picture-placement lot-picture-generation avatar-material-contract avatar-lighting-contract)
    string(REPLACE "-" "_" lighting_source "${lighting_test}")
    add_executable(odh-${lighting_test} tests/${lighting_source}.cpp)
    target_link_libraries(odh-${lighting_test} PRIVATE odh_engine)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
      target_compile_options(odh-${lighting_test} PRIVATE -g0)
      target_link_options(odh-${lighting_test} PRIVATE -Wl,--strip-debug)
    endif()
    add_test(NAME ${lighting_test} COMMAND odh-${lighting_test})
  endforeach()
  add_executable(odh-lot-rezone-transaction tests/lot_rezone_transaction.cpp)
  target_link_libraries(odh-lot-rezone-transaction PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-lot-rezone-transaction PRIVATE -g0)
    target_link_options(odh-lot-rezone-transaction PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME lot-rezone-transaction COMMAND odh-lot-rezone-transaction)
  add_executable(odh-original-settings-contract ../tests/original_settings_view.cpp)
  target_link_libraries(odh-original-settings-contract PRIVATE odh_original_ui)
  add_test(NAME original-settings-contract COMMAND odh-original-settings-contract)
  add_executable(odh-desktop-options-bindings tests/desktop_options_bindings.cpp)
  target_link_libraries(odh-desktop-options-bindings PRIVATE odh_engine)
  add_test(NAME desktop-options-bindings COMMAND odh-desktop-options-bindings)
  add_executable(odh-house-panel-metrics-contract ../tests/house_panel_metrics.cpp)
  target_link_libraries(odh-house-panel-metrics-contract PRIVATE odh_original_ui)
  add_test(NAME house-panel-metrics-contract COMMAND odh-house-panel-metrics-contract)
  # Explicit resource-free matrix: pass a new disposable directory as argv[1].
  # It is deliberately not an automatic asset-backed gameplay or Save test.
  add_executable(odh-ts1-resource-patch-matrix EXCLUDE_FROM_ALL tests/ts1_resource_patch_matrix.cpp)
  target_link_libraries(odh-ts1-resource-patch-matrix PRIVATE odh_engine)
  add_executable(odh-original-crystal-projection tests/original_crystal_projection.cpp)
  target_link_libraries(odh-original-crystal-projection PRIVATE odh_engine)
  add_test(NAME original-crystal-projection COMMAND odh-original-crystal-projection)
  add_executable(odh-cas-text-encoding-contract tests/cas_text_encoding_contract.cpp)
  target_link_libraries(odh-cas-text-encoding-contract PRIVATE odh_engine)
  add_test(NAME cas-text-encoding-contract COMMAND odh-cas-text-encoding-contract)
  add_executable(odh-suit-host-contract tests/suit_host_contract.cpp)
  target_link_libraries(odh-suit-host-contract PRIVATE odh_engine)
  add_test(NAME suit-host-contract COMMAND odh-suit-host-contract)
  add_executable(odh-cas-person-data-contract tests/cas_person_data_contract.cpp)
  target_link_libraries(odh-cas-person-data-contract PRIVATE odh_engine)
  add_test(NAME cas-person-data-contract COMMAND odh-cas-person-data-contract)
  add_executable(odh-dialog-personal-text-contract tests/dialog_personal_text_contract.cpp)
  target_link_libraries(odh-dialog-personal-text-contract PRIVATE odh_engine)
  add_test(NAME dialog-personal-text-contract COMMAND odh-dialog-personal-text-contract ${CMAKE_CURRENT_BINARY_DIR}/dialog-personal-text-fixtures)
  add_executable(odh-game-font-text-backend tests/game_font_text_backend.cpp)
  target_include_directories(odh-game-font-text-backend PRIVATE "${ODH_ENGINE_SOURCE_ROOT}/third_party/sheenbidi/Headers")
  target_link_libraries(odh-game-font-text-backend PRIVATE odh_engine)
  add_test(NAME game-font-text-backend COMMAND odh-game-font-text-backend)
  add_executable(odh-thai-line-breaks tests/thai_line_breaks.cpp)
  target_link_libraries(odh-thai-line-breaks PRIVATE odh_engine)
  add_test(NAME thai-line-breaks COMMAND odh-thai-line-breaks
    ${CMAKE_CURRENT_SOURCE_DIR}/odh-engine/src/third_party/thai_dictionary/thai-breaks.bin)
  add_executable(odh-save-import-policy-contract tests/save_import_policy_contract.cpp)
  target_link_libraries(odh-save-import-policy-contract PRIVATE odh_engine)
  add_test(NAME save-import-policy-contract COMMAND odh-save-import-policy-contract)
  add_executable(odh-family-import-recovery tests/family_import_recovery.cpp)
  target_link_libraries(odh-family-import-recovery PRIVATE odh_engine)
  add_test(NAME family-import-recovery COMMAND odh-family-import-recovery)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    foreach(contract odh-save-import-policy-contract odh-family-import-recovery)
      target_compile_options(${contract} PRIVATE -g0)
      target_link_options(${contract} PRIVATE -Wl,--strip-debug)
    endforeach()
  endif()
  add_executable(odh-neighbourhood-template-reads tests/neighbourhood_template_reads.cpp)
  target_link_libraries(odh-neighbourhood-template-reads PRIVATE odh_engine)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-neighbourhood-template-reads PRIVATE -g0)
    target_link_options(odh-neighbourhood-template-reads PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME neighbourhood-template-reads COMMAND odh-neighbourhood-template-reads)
  add_executable(odh-expansion-lot-map-contract tests/expansion_lot_map_contract.cpp)
  target_link_libraries(odh-expansion-lot-map-contract PRIVATE odh_engine)
  add_test(NAME expansion-lot-map-contract COMMAND odh-expansion-lot-map-contract)
  add_executable(odh-ts1-event-camera-focus-contract tests/ts1_event_camera_focus_contract.cpp)
  target_link_libraries(odh-ts1-event-camera-focus-contract PRIVATE odh_engine)
  add_test(NAME ts1-event-camera-focus-contract COMMAND odh-ts1-event-camera-focus-contract)
  add_executable(odh-ts1-inventory-target-contract tests/ts1_inventory_target_contract.cpp)
  target_link_libraries(odh-ts1-inventory-target-contract PRIVATE odh_engine)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-ts1-inventory-target-contract PRIVATE -g0)
    target_link_options(odh-ts1-inventory-target-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME ts1-inventory-target-contract COMMAND odh-ts1-inventory-target-contract)
  add_executable(odh-terrain-info-contract tests/terrain_info_contract.cpp)
  target_link_libraries(odh-terrain-info-contract PRIVATE odh_engine)
  add_test(NAME terrain-info-contract COMMAND odh-terrain-info-contract)
  add_executable(odh-travel-party-contract tests/travel_party_contract.cpp)
  target_link_libraries(odh-travel-party-contract PRIVATE odh_engine)
  add_test(NAME travel-party-contract COMMAND odh-travel-party-contract)
  add_executable(odh-desktop-expansion-contract ../tests/desktop_expansion_panels.cpp)
  target_link_libraries(odh-desktop-expansion-contract PRIVATE odh_engine)
  add_test(NAME desktop-expansion-contract COMMAND odh-desktop-expansion-contract)
  add_executable(odh-career-popup-text-contract tests/career_popup_text_contract.cpp)
  target_link_libraries(odh-career-popup-text-contract PRIVATE odh_original_ui)
  add_test(NAME career-popup-text-contract COMMAND odh-career-popup-text-contract)
  add_executable(odh-desktop-live-panel-contract ../tests/live_panel_view.cpp)
  target_link_libraries(odh-desktop-live-panel-contract PRIVATE odh_original_ui)
  add_test(NAME desktop-live-panel-contract COMMAND odh-desktop-live-panel-contract)
  add_executable(odh-desktop-ui-strings-contract ../tests/linux_ui_strings.cpp)
  target_link_libraries(odh-desktop-ui-strings-contract PRIVATE odh_original_ui)
  add_test(NAME desktop-ui-strings-contract COMMAND odh-desktop-ui-strings-contract)
  add_executable(odh-phonebook-dialog-contract tests/phonebook_dialog_contract.cpp)
  target_link_libraries(odh-phonebook-dialog-contract PRIVATE odh_engine)
  add_test(NAME phonebook-dialog-contract COMMAND odh-phonebook-dialog-contract)
  add_executable(odh-dialog-response-contract tests/dialog_response_contract.cpp)
  target_link_libraries(odh-dialog-response-contract PRIVATE odh_engine)
  add_test(NAME dialog-response-contract COMMAND odh-dialog-response-contract)
  add_executable(odh-shared-career-dialog-text-contract ../tests/career_dialog_text.cpp)
  target_link_libraries(odh-shared-career-dialog-text-contract PRIVATE odh_original_ui)
  add_test(NAME shared-career-dialog-text-contract COMMAND odh-shared-career-dialog-text-contract)
  add_executable(odh-career-dialog-contract tests/career_dialog_contract.cpp)
  target_link_libraries(odh-career-dialog-contract PRIVATE odh_engine)
  add_test(NAME career-dialog-contract COMMAND odh-career-dialog-contract)
  add_executable(odh-ts1-routing-footprint tests/ts1_routing_footprint.cpp)
  target_link_libraries(odh-ts1-routing-footprint PRIVATE odh_engine)
  add_test(NAME ts1-routing-footprint COMMAND odh-ts1-routing-footprint)
  add_executable(odh-frame-return-observer tests/frame_return_observer.cpp)
  target_link_libraries(odh-frame-return-observer PRIVATE odh_engine)
  add_test(NAME frame-return-observer COMMAND odh-frame-return-observer)
  add_executable(odh-ts1-deferred-removal tests/ts1_deferred_removal.cpp)
  target_link_libraries(odh-ts1-deferred-removal PRIVATE odh_engine)
  add_test(NAME ts1-deferred-removal COMMAND odh-ts1-deferred-removal)
  add_executable(odh-ts1-pending-removal-checkpoint tests/ts1_pending_removal_checkpoint.cpp)
  target_link_libraries(odh-ts1-pending-removal-checkpoint PRIVATE odh_engine)
  add_test(NAME ts1-pending-removal-checkpoint COMMAND odh-ts1-pending-removal-checkpoint)
  add_executable(odh-ts1-animation-clock tests/ts1_animation_clock.cpp)
  target_link_libraries(odh-ts1-animation-clock PRIVATE odh_engine)
  add_test(NAME ts1-animation-clock COMMAND odh-ts1-animation-clock)
  add_executable(odh-ts1-animation-channels tests/ts1_animation_channels.cpp)
  target_link_libraries(odh-ts1-animation-channels PRIVATE odh_engine)
  add_test(NAME ts1-animation-channels COMMAND odh-ts1-animation-channels)
  add_executable(odh-ts1-script-animation-contract tests/ts1_script_animation_contract.cpp)
  target_link_libraries(odh-ts1-script-animation-contract PRIVATE odh_engine)
  add_test(NAME ts1-script-animation-contract COMMAND odh-ts1-script-animation-contract)
  add_executable(odh-ts1-carry-lifecycle tests/ts1_carry_lifecycle.cpp)
  target_link_libraries(odh-ts1-carry-lifecycle PRIVATE odh_engine)
  add_test(NAME ts1-carry-lifecycle COMMAND odh-ts1-carry-lifecycle)
  add_executable(odh-ts1-reach-source-contract tests/ts1_reach_source_contract.cpp)
  target_link_libraries(odh-ts1-reach-source-contract PRIVATE odh_engine)
  add_test(NAME ts1-reach-source-contract COMMAND odh-ts1-reach-source-contract)
  add_executable(odh-ts1-animation-binding-events tests/ts1_animation_binding_events.cpp)
  target_link_libraries(odh-ts1-animation-binding-events PRIVATE odh_engine)
  add_test(NAME ts1-animation-binding-events COMMAND odh-ts1-animation-binding-events)
  add_executable(odh-ts1-animation-controller-checkpoint-contract tests/ts1_animation_controller_checkpoint_contract.cpp)
  target_link_libraries(odh-ts1-animation-controller-checkpoint-contract PRIVATE odh_engine)
  add_test(NAME ts1-animation-controller-checkpoint-contract COMMAND odh-ts1-animation-controller-checkpoint-contract)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    foreach(contract odh-ts1-script-animation-contract odh-ts1-carry-lifecycle
        odh-ts1-animation-binding-events odh-ts1-animation-controller-checkpoint-contract
        odh-ts1-reach-source-contract)
      target_compile_options(${contract} PRIVATE -g0)
      target_link_options(${contract} PRIVATE -Wl,--strip-debug)
    endforeach()
  endif()
  add_executable(odh-ts1-background-checkpoint-contract tests/ts1_background_checkpoint_contract.cpp)
  target_link_libraries(odh-ts1-background-checkpoint-contract PRIVATE odh_engine)
  add_test(NAME ts1-background-checkpoint-contract COMMAND odh-ts1-background-checkpoint-contract)
  add_executable(odh-ts1-quaternion-blend tests/ts1_quaternion_blend.cpp)
  target_link_libraries(odh-ts1-quaternion-blend PRIVATE odh_engine)
  add_test(NAME ts1-quaternion-blend COMMAND odh-ts1-quaternion-blend)
  add_executable(odh-ts1-quaternion-render tests/ts1_quaternion_render.cpp)
  target_link_libraries(odh-ts1-quaternion-render PRIVATE odh_engine)
  add_test(NAME ts1-quaternion-render COMMAND odh-ts1-quaternion-render)
  add_executable(odh-ts1-route-continuation tests/ts1_route_continuation.cpp)
  target_link_libraries(odh-ts1-route-continuation PRIVATE odh_engine)
  add_test(NAME ts1-route-continuation COMMAND odh-ts1-route-continuation)
  add_executable(odh-ts1-motion-request-contract tests/ts1_motion_request_contract.cpp)
  target_link_libraries(odh-ts1-motion-request-contract PRIVATE odh_engine)
  add_executable(odh-ts1-motion-checkpoint-contract tests/ts1_motion_checkpoint_contract.cpp)
  target_link_libraries(odh-ts1-motion-checkpoint-contract PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    foreach(contract odh-ts1-motion-request-contract odh-ts1-motion-checkpoint-contract)
      target_compile_options(${contract} PRIVATE -g0)
      target_link_options(${contract} PRIVATE -Wl,--strip-debug)
    endforeach()
  endif()
  add_test(NAME ts1-motion-request-contract COMMAND odh-ts1-motion-request-contract)
  add_test(NAME ts1-motion-checkpoint-contract COMMAND odh-ts1-motion-checkpoint-contract)
  add_executable(odh-ts1-body-facing-contract tests/ts1_body_facing_contract.cpp)
  target_link_libraries(odh-ts1-body-facing-contract PRIVATE odh_engine)
  add_test(NAME ts1-body-facing-contract COMMAND odh-ts1-body-facing-contract)
  add_executable(odh-ts1-motion-owner-lifecycle-contract tests/ts1_motion_owner_lifecycle_contract.cpp)
  target_link_libraries(odh-ts1-motion-owner-lifecycle-contract PRIVATE odh_engine)
  add_test(NAME ts1-motion-owner-lifecycle-contract COMMAND odh-ts1-motion-owner-lifecycle-contract)
  add_executable(odh-ts1-route-facing-contract tests/ts1_route_facing_contract.cpp)
  target_link_libraries(odh-ts1-route-facing-contract PRIVATE odh_engine)
  add_test(NAME ts1-route-facing-contract COMMAND odh-ts1-route-facing-contract)
  add_executable(odh-ts1-original-route-graph-contract tests/ts1_original_route_graph_contract.cpp)
  target_link_libraries(odh-ts1-original-route-graph-contract PRIVATE odh_engine)
  add_test(NAME ts1-original-route-graph-contract COMMAND odh-ts1-original-route-graph-contract)
  add_executable(odh-ts1-original-route-scene-contract tests/ts1_original_route_scene_contract.cpp)
  target_link_libraries(odh-ts1-original-route-scene-contract PRIVATE odh_engine)
  add_test(NAME ts1-original-route-scene-contract COMMAND odh-ts1-original-route-scene-contract)
  add_executable(odh-ts1-object-manager-order-contract tests/ts1_object_manager_order_contract.cpp)
  target_link_libraries(odh-ts1-object-manager-order-contract PRIVATE odh_engine)
  add_test(NAME ts1-object-manager-order-contract COMMAND odh-ts1-object-manager-order-contract)
  add_executable(odh-ts1-numeric-footprint-contract tests/ts1_numeric_footprint_contract.cpp)
  target_link_libraries(odh-ts1-numeric-footprint-contract PRIVATE odh_engine)
  add_test(NAME ts1-numeric-footprint-contract COMMAND odh-ts1-numeric-footprint-contract)
  add_executable(odh-ts1-spatial-checkpoint-contract tests/ts1_spatial_checkpoint_contract.cpp)
  target_link_libraries(odh-ts1-spatial-checkpoint-contract PRIVATE odh_engine)
  add_test(NAME ts1-spatial-checkpoint-contract COMMAND odh-ts1-spatial-checkpoint-contract)
  add_executable(odh-ts1-route-obstacle-callback-contract tests/ts1_route_obstacle_callback_contract.cpp)
  target_link_libraries(odh-ts1-route-obstacle-callback-contract PRIVATE odh_engine)
  add_test(NAME ts1-route-obstacle-callback-contract COMMAND odh-ts1-route-obstacle-callback-contract)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    foreach(contract odh-ts1-route-obstacle-callback-contract odh-ts1-numeric-footprint-contract
        odh-ts1-spatial-checkpoint-contract odh-ts1-original-route-scene-contract
        odh-ts1-original-route-graph-contract odh-ts1-object-manager-order-contract)
      target_compile_options(${contract} PRIVATE -g0)
      target_link_options(${contract} PRIVATE -Wl,--strip-debug)
    endforeach()
  endif()
  add_executable(odh-ts1-slot-metadata tests/ts1_slot_metadata.cpp)
  target_link_libraries(odh-ts1-slot-metadata PRIVATE odh_engine)
  add_test(NAME ts1-slot-metadata COMMAND odh-ts1-slot-metadata)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-ts1-slot-metadata PRIVATE -g0)
    target_link_options(odh-ts1-slot-metadata PRIVATE -Wl,--strip-debug)
  endif()
  add_executable(odh-ts1-hierarchy-runtime-contract tests/ts1_hierarchy_runtime_contract.cpp)
  target_link_libraries(odh-ts1-hierarchy-runtime-contract PRIVATE odh_engine)
  add_test(NAME ts1-hierarchy-runtime-contract COMMAND odh-ts1-hierarchy-runtime-contract)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-ts1-hierarchy-runtime-contract PRIVATE -g0)
    target_link_options(odh-ts1-hierarchy-runtime-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_executable(odh-ts1-hierarchy-persistence-contract tests/ts1_hierarchy_persistence_contract.cpp)
  target_link_libraries(odh-ts1-hierarchy-persistence-contract PRIVATE odh_engine)
  add_test(NAME ts1-hierarchy-persistence-contract COMMAND odh-ts1-hierarchy-persistence-contract)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-ts1-hierarchy-persistence-contract PRIVATE -g0)
    target_link_options(odh-ts1-hierarchy-persistence-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_executable(odh-ts1-fresh-lifecycle tests/ts1_fresh_lifecycle.cpp)
  target_link_libraries(odh-ts1-fresh-lifecycle PRIVATE odh_engine)
  add_test(NAME ts1-fresh-lifecycle COMMAND odh-ts1-fresh-lifecycle)
  add_executable(odh-ts1-person-birth-contract tests/ts1_person_birth_contract.cpp)
  target_link_libraries(odh-ts1-person-birth-contract PRIVATE odh_engine)
  add_test(NAME ts1-person-birth-contract COMMAND odh-ts1-person-birth-contract)
  add_executable(odh-ts1-behavior-identity-contract tests/ts1_behavior_identity_contract.cpp)
  target_link_libraries(odh-ts1-behavior-identity-contract PRIVATE odh_engine)
  add_test(NAME ts1-behavior-identity-contract COMMAND odh-ts1-behavior-identity-contract)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-ts1-behavior-identity-contract PRIVATE -g0)
    target_link_options(odh-ts1-behavior-identity-contract PRIVATE -Wl,--strip-debug)
  endif()
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-ts1-person-birth-contract PRIVATE -g0 -fno-fast-math -ffp-contract=off)
    target_link_options(odh-ts1-person-birth-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_executable(odh-ts1-portal-terminal-contract tests/ts1_portal_terminal_contract.cpp)
  target_link_libraries(odh-ts1-portal-terminal-contract PRIVATE odh_engine)
  add_test(NAME ts1-portal-terminal-contract COMMAND odh-ts1-portal-terminal-contract)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-ts1-portal-terminal-contract PRIVATE -g0 -fno-fast-math -ffp-contract=off)
    target_link_options(odh-ts1-portal-terminal-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_executable(odh-ts1-locomotion-transition-contract tests/ts1_locomotion_transition_contract.cpp)
  target_link_libraries(odh-ts1-locomotion-transition-contract PRIVATE odh_engine)
  add_test(NAME ts1-locomotion-transition-contract COMMAND odh-ts1-locomotion-transition-contract)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-ts1-locomotion-transition-contract PRIVATE -g0 -fno-fast-math -ffp-contract=off)
    target_link_options(odh-ts1-locomotion-transition-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_executable(odh-ts1-locomotion-contract tests/ts1_locomotion_contract.cpp)
  target_link_libraries(odh-ts1-locomotion-contract PRIVATE odh_engine)
  add_test(NAME ts1-locomotion-contract COMMAND odh-ts1-locomotion-contract)
  add_executable(odh-ts1-weighted-route-contract tests/ts1_weighted_route_contract.cpp)
  target_link_libraries(odh-ts1-weighted-route-contract PRIVATE odh_engine)
  add_test(NAME ts1-weighted-route-contract COMMAND odh-ts1-weighted-route-contract)
  add_executable(odh-ts1-relative-position-contract tests/ts1_relative_position_contract.cpp)
  target_link_libraries(odh-ts1-relative-position-contract PRIVATE odh_engine)
  add_test(NAME ts1-relative-position-contract COMMAND odh-ts1-relative-position-contract)
  add_executable(odh-ts1-height-quad-persistence tests/ts1_height_quad_persistence.cpp)
  target_link_libraries(odh-ts1-height-quad-persistence PRIVATE odh_engine)
  add_test(NAME ts1-height-quad-persistence COMMAND odh-ts1-height-quad-persistence)
  add_executable(odh-interaction-checkpoint-route-contract tests/interaction_checkpoint_route_contract.cpp)
  target_link_libraries(odh-interaction-checkpoint-route-contract PRIVATE odh_engine)
  add_test(NAME interaction-checkpoint-route-contract COMMAND odh-interaction-checkpoint-route-contract)
  add_executable(odh-motive-persistence tests/motive_persistence.cpp)
  target_compile_features(odh-motive-persistence PRIVATE cxx_std_17)
  target_include_directories(odh-motive-persistence PRIVATE odh-engine/src)
  add_test(NAME motive-persistence COMMAND odh-motive-persistence)
  add_executable(odh-objm-person-motive-order tests/objm_person_motive_order.cpp)
  target_link_libraries(odh-objm-person-motive-order PRIVATE odh_engine)
  add_test(NAME objm-person-motive-order COMMAND odh-objm-person-motive-order)
  add_executable(odh-ts1-rng-scope tests/ts1_rng_scope.cpp)
  target_link_libraries(odh-ts1-rng-scope PRIVATE odh_engine)
  add_test(NAME ts1-rng-scope COMMAND odh-ts1-rng-scope)
  add_executable(odh-ts1-global-definition tests/ts1_global_definition.cpp)
  target_compile_features(odh-ts1-global-definition PRIVATE cxx_std_17)
  target_include_directories(odh-ts1-global-definition PRIVATE odh-engine/src)
  add_test(NAME ts1-global-definition COMMAND odh-ts1-global-definition)

  add_executable(odh-simi-clock tests/simi_clock.cpp)
  target_link_libraries(odh-simi-clock PRIVATE odh_engine)
  add_test(NAME simi-clock COMMAND odh-simi-clock)
  add_executable(odh-ts1-budget-contract tests/ts1_budget_contract.cpp)
  target_link_libraries(odh-ts1-budget-contract PRIVATE odh_engine)
  add_test(NAME ts1-budget-contract COMMAND odh-ts1-budget-contract)
  add_executable(odh-ts1-daily-budget tests/ts1_daily_budget.cpp)
  target_link_libraries(odh-ts1-daily-budget PRIVATE odh_engine)
  add_test(NAME ts1-daily-budget COMMAND odh-ts1-daily-budget)
  add_executable(odh-ts1-budget-persistence tests/ts1_budget_persistence.cpp)
  target_link_libraries(odh-ts1-budget-persistence PRIVATE odh_engine)
  add_test(NAME ts1-budget-persistence COMMAND odh-ts1-budget-persistence)
  add_executable(odh-ts1-object-initial-state tests/ts1_object_initial_state.cpp)
  target_link_libraries(odh-ts1-object-initial-state PRIVATE odh_engine)
  add_test(NAME ts1-object-initial-state COMMAND odh-ts1-object-initial-state)
  add_executable(odh-ts1-object-use tests/ts1_object_use.cpp)
  target_link_libraries(odh-ts1-object-use PRIVATE odh_engine)
  add_test(NAME ts1-object-use COMMAND odh-ts1-object-use)
  add_executable(odh-original-scheduler-contract tests/original_scheduler_contract.cpp)
  target_link_libraries(odh-original-scheduler-contract PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-original-scheduler-contract PRIVATE -g0)
    target_link_options(odh-original-scheduler-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME original-scheduler-contract COMMAND odh-original-scheduler-contract)
  add_executable(odh-ts1-dispatch-cadence tests/ts1_dispatch_cadence.cpp)
  target_link_libraries(odh-ts1-dispatch-cadence PRIVATE odh_engine)
  add_test(NAME ts1-dispatch-cadence COMMAND odh-ts1-dispatch-cadence)
  add_executable(odh-ts1-visual-interpolation tests/ts1_visual_interpolation.cpp)
  target_link_libraries(odh-ts1-visual-interpolation PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-ts1-visual-interpolation PRIVATE -g0)
    target_link_options(odh-ts1-visual-interpolation PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME ts1-visual-interpolation COMMAND odh-ts1-visual-interpolation)
  add_executable(odh-ts1-footprint-wall-contract tests/ts1_footprint_wall_contract.cpp)
  target_link_libraries(odh-ts1-footprint-wall-contract PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-ts1-footprint-wall-contract PRIVATE -g0)
    target_link_options(odh-ts1-footprint-wall-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME ts1-footprint-wall-contract COMMAND odh-ts1-footprint-wall-contract)
  add_executable(odh-ts1-scheduler-persistence tests/ts1_scheduler_persistence.cpp)
  target_link_libraries(odh-ts1-scheduler-persistence PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-ts1-scheduler-persistence PRIVATE -g0)
    target_link_options(odh-ts1-scheduler-persistence PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME ts1-scheduler-persistence COMMAND odh-ts1-scheduler-persistence)
  add_executable(odh-ts1-offworld-room tests/ts1_offworld_room.cpp)
  target_link_libraries(odh-ts1-offworld-room PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-ts1-offworld-room PRIVATE -g0)
    target_link_options(odh-ts1-offworld-room PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME ts1-offworld-room COMMAND odh-ts1-offworld-room)
  add_executable(odh-environment-score tests/environment_score.cpp)
  target_compile_features(odh-environment-score PRIVATE cxx_std_17)
  target_include_directories(odh-environment-score PRIVATE odh-engine/src)
  add_test(NAME environment-score COMMAND odh-environment-score)
  add_executable(odh-environment-geometry tests/environment_geometry.cpp)
  target_compile_features(odh-environment-geometry PRIVATE cxx_std_17)
  target_include_directories(odh-environment-geometry PRIVATE odh-engine/src)
  add_test(NAME environment-geometry COMMAND odh-environment-geometry)
  add_executable(odh-original-autonomy-contract tests/original_autonomy_contract.cpp)
  target_link_libraries(odh-original-autonomy-contract PRIVATE odh_engine)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-original-autonomy-contract PRIVATE -g0)
    target_link_options(odh-original-autonomy-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME original-autonomy-contract COMMAND odh-original-autonomy-contract)
  add_executable(odh-ts1-slot-geometry-contract tests/ts1_slot_geometry_contract.cpp)
  target_link_libraries(odh-ts1-slot-geometry-contract PRIVATE odh_engine)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-ts1-slot-geometry-contract PRIVATE -g0)
    target_link_options(odh-ts1-slot-geometry-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME ts1-slot-geometry-contract COMMAND odh-ts1-slot-geometry-contract)
  add_executable(odh-ts1-authored-slot-consumer-contract tests/ts1_authored_slot_consumer_contract.cpp)
  target_link_libraries(odh-ts1-authored-slot-consumer-contract PRIVATE odh_engine)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-ts1-authored-slot-consumer-contract PRIVATE -g0)
    target_link_options(odh-ts1-authored-slot-consumer-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME ts1-authored-slot-consumer-contract COMMAND odh-ts1-authored-slot-consumer-contract)
  add_executable(odh-original-action-queue-contract tests/original_action_queue_contract.cpp)
  target_link_libraries(odh-original-action-queue-contract PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-original-action-queue-contract PRIVATE -g0)
    target_link_options(odh-original-action-queue-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME original-action-queue-contract COMMAND odh-original-action-queue-contract)
  add_executable(odh-relative-position-contract tests/relative_position_contract.cpp)
  target_link_libraries(odh-relative-position-contract PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-relative-position-contract PRIVATE -g0)
    target_link_options(odh-relative-position-contract PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME relative-position-contract COMMAND odh-relative-position-contract)
  add_test(NAME relative-position-collision-contract COMMAND odh-relative-position-contract --collision)
  add_executable(odh-check-query-isolation tests/check_query_isolation.cpp)
  target_link_libraries(odh-check-query-isolation PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-check-query-isolation PRIVATE -g0)
    target_link_options(odh-check-query-isolation PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME check-query-isolation COMMAND odh-check-query-isolation)
  add_executable(odh-saved-object-lifecycle tests/saved_object_lifecycle.cpp)
  target_link_libraries(odh-saved-object-lifecycle PRIVATE odh_engine)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-saved-object-lifecycle PRIVATE -g0)
    target_link_options(odh-saved-object-lifecycle PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME saved-object-lifecycle COMMAND odh-saved-object-lifecycle)

  add_executable(odh-thread-return-yield tests/thread_return_yield.cpp)
  target_link_libraries(odh-thread-return-yield PRIVATE odh_engine)
  add_test(NAME thread-return-yield COMMAND odh-thread-return-yield)
  add_executable(odh-neighbour-reconciliation tests/neighbour_reconciliation.cpp)
  target_link_libraries(odh-neighbour-reconciliation PRIVATE odh_engine)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-neighbour-reconciliation PRIVATE -g0)
    target_link_options(odh-neighbour-reconciliation PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME neighbour-reconciliation COMMAND odh-neighbour-reconciliation)
  add_executable(odh-social-reference-integrity tests/social_reference_integrity.cpp)
  target_link_libraries(odh-social-reference-integrity PRIVATE odh_engine)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(odh-social-reference-integrity PRIVATE -g0)
    target_link_options(odh-social-reference-integrity PRIVATE -Wl,--strip-debug)
  endif()
  add_test(NAME social-reference-integrity COMMAND odh-social-reference-integrity)
  add_executable(odh-family-admission-contract tests/family_admission_contract.cpp)
  target_link_libraries(odh-family-admission-contract PRIVATE odh_engine)
  add_test(NAME family-admission-contract COMMAND odh-family-admission-contract)
  add_executable(odh-magic-move-in tests/magic_move_in.cpp)
  target_link_libraries(odh-magic-move-in PRIVATE odh_engine)
  add_test(NAME magic-move-in COMMAND odh-magic-move-in)
  add_test(NAME magic-private-profile COMMAND odh-magic-move-in --private-profile)
  add_executable(odh-lot-pick-response-contract tests/lot_pick_response_contract.cpp)
  target_link_libraries(odh-lot-pick-response-contract PRIVATE odh_engine)
  add_test(NAME lot-pick-response-contract COMMAND odh-lot-pick-response-contract)
  add_executable(odh-app-frame-boundary-flow EXCLUDE_FROM_ALL tests/app_frame_boundary_flow.cpp)
  target_link_libraries(odh-app-frame-boundary-flow PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-app-frame-boundary-flow PRIVATE -g0)
    target_link_options(odh-app-frame-boundary-flow PRIVATE -Wl,--strip-debug)
  endif()
  add_executable(odh-avatar-slot-flow EXCLUDE_FROM_ALL tests/avatar_slot_flow.cpp)
  target_link_libraries(odh-avatar-slot-flow PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-avatar-slot-flow PRIVATE -g0)
    target_link_options(odh-avatar-slot-flow PRIVATE -Wl,--strip-debug)
  endif()
  # Asset-backed integration runner: explicitly invoked with isolated game/save
  # roots, rather than included in the resource-free CTest suite.
  add_executable(odh-residential-autonomy-flow EXCLUDE_FROM_ALL tests/residential_autonomy_flow.cpp)
  target_link_libraries(odh-residential-autonomy-flow PRIVATE odh_engine)
  if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_compile_options(odh-residential-autonomy-flow PRIVATE -g0)
    target_link_options(odh-residential-autonomy-flow PRIVATE -Wl,--strip-debug)
  endif()
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID AND NOT CMAKE_CROSSCOMPILING)
    add_executable(odh-vita-printf-compat
      platform/vita/PrintfFormatCompat.cpp tests/vita_printf_compat.cpp)
    target_compile_features(odh-vita-printf-compat PRIVATE cxx_std_17)
    target_compile_options(odh-vita-printf-compat PRIVATE
      -fno-builtin -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0)
    target_link_options(odh-vita-printf-compat PRIVATE
      "-Wl,--wrap=printf,--wrap=fprintf,--wrap=sprintf,--wrap=snprintf,--wrap=vprintf,--wrap=vfprintf,--wrap=vsprintf,--wrap=vsnprintf,--wrap=malloc")
    add_test(NAME vita-printf-compat COMMAND odh-vita-printf-compat)
  endif()
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    add_executable(odh-language-setup-contract
      ${PROJECT_SOURCE_DIR}/tests/language_setup.cpp
      ${PROJECT_SOURCE_DIR}/tools/linux_language_setup.cpp
      ${PROJECT_SOURCE_DIR}/tools/linux_user_config.cpp
      ${PROJECT_SOURCE_DIR}/tools/neighborhood_storage.cpp)
    target_link_libraries(odh-language-setup-contract PRIVATE odh_original_ui)
    add_test(NAME language-setup-contract
      COMMAND odh-language-setup-contract ${CMAKE_CURRENT_BINARY_DIR})
  endif()
  # Host filesystem policy, with synthetic device labels on Linux only.
  # These fixtures do not establish console filesystem or hardware execution.
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    foreach(host_path_case pc switch vita)
      add_executable(odh-host-paths-${host_path_case} tests/host_resource_paths.cpp)
      target_compile_features(odh-host-paths-${host_path_case} PRIVATE cxx_std_17)
      target_include_directories(odh-host-paths-${host_path_case} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../include")
      if(host_path_case STREQUAL "switch")
        target_compile_definitions(odh-host-paths-${host_path_case} PRIVATE __SWITCH__)
      elseif(host_path_case STREQUAL "vita")
        target_compile_definitions(odh-host-paths-${host_path_case} PRIVATE __vita__)
      endif()
      add_test(NAME host-paths-${host_path_case}
        COMMAND odh-host-paths-${host_path_case} "${CMAKE_CURRENT_BINARY_DIR}")
    endforeach()
    add_executable(odh-bootstrap-unique-copy tests/bootstrap_unique_copy.cpp)
    target_link_libraries(odh-bootstrap-unique-copy PRIVATE odh_engine)
    add_test(NAME bootstrap-unique-copy COMMAND odh-bootstrap-unique-copy "${CMAKE_CURRENT_BINARY_DIR}")
  endif()
  add_executable(odh-console-device-paths tests/console_device_paths.cpp)
  target_compile_features(odh-console-device-paths PRIVATE cxx_std_17)
  add_test(NAME console-device-paths COMMAND odh-console-device-paths)
  add_executable(odh-visit-persistence-contract tests/visit_persistence_contract.cpp)
  target_link_libraries(odh-visit-persistence-contract PRIVATE odh_engine)
  add_test(NAME visit-persistence-contract COMMAND odh-visit-persistence-contract)
  add_executable(odh-ngbh-tail-persistence-contract tests/ngbh_tail_persistence_contract.cpp)
  target_link_libraries(odh-ngbh-tail-persistence-contract PRIVATE odh_engine)
  add_test(NAME ngbh-tail-persistence-contract COMMAND odh-ngbh-tail-persistence-contract)
  add_executable(odh-empty-object-snapshot tests/empty_object_snapshot.cpp)
  target_link_libraries(odh-empty-object-snapshot PRIVATE odh_engine)
  add_test(NAME empty-object-snapshot COMMAND odh-empty-object-snapshot)
  add_executable(odh-head-seek-contract tests/head_seek_contract.cpp)
  target_link_libraries(odh-head-seek-contract PRIVATE odh_engine)
  add_test(NAME head-seek-contract COMMAND odh-head-seek-contract)
  add_executable(odh-player-action-contract tests/player_action_contract.cpp)
  target_link_libraries(odh-player-action-contract PRIVATE odh_engine)
  add_test(NAME player-action-contract COMMAND odh-player-action-contract)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT ANDROID)
    find_package(Threads REQUIRED)
    add_executable(odh-vita-neighbor-walk-contract tests/vita_neighbor_walk_contract.cpp)
    target_include_directories(odh-vita-neighbor-walk-contract PRIVATE odh-engine/src)
    add_test(NAME vita-neighbor-walk-contract COMMAND odh-vita-neighbor-walk-contract)
    add_executable(odh-vita-scene-mailbox-contract
      tests/vita_scene_mailbox_contract.cpp
      platform/vita/VitaFrameWorker.cpp
      platform/vita/VitaDisplayClock.cpp
      platform/vita/VitaLotProducer.cpp
      platform/vita/VitaPoseComposer.cpp
      platform/vita/VitaRawSpriteComposer.cpp
      platform/vita/VitaSceneStage.cpp
      platform/vita/VitaScenePlan.cpp
      platform/vita/retained_renderer/render/draw_list.cpp)
    target_include_directories(odh-vita-scene-mailbox-contract PRIVATE platform/vita platform/vita/retained_renderer)
    target_link_libraries(odh-vita-scene-mailbox-contract PRIVATE odh_engine Threads::Threads)
    add_test(NAME vita-scene-mailbox-contract COMMAND odh-vita-scene-mailbox-contract)
    add_executable(odh-vita-large-region-contract tests/vita_large_region_contract.cpp platform/vita/VitaLargeRegion.cpp)
    target_include_directories(odh-vita-large-region-contract PRIVATE platform/vita)
    target_compile_features(odh-vita-large-region-contract PRIVATE cxx_std_17)
    target_link_libraries(odh-vita-large-region-contract PRIVATE Threads::Threads)
    add_test(NAME vita-large-region-contract COMMAND odh-vita-large-region-contract)
    add_executable(odh-vita-sprite-payload-cache-contract tests/vita_sprite_payload_cache_contract.cpp)
    target_include_directories(odh-vita-sprite-payload-cache-contract PRIVATE odh-engine/src)
    target_compile_features(odh-vita-sprite-payload-cache-contract PRIVATE cxx_std_17)
    add_test(NAME vita-sprite-payload-cache-contract COMMAND odh-vita-sprite-payload-cache-contract)
    add_executable(odh-vita-sprite-runs-contract tests/vita_sprite_runs_contract.cpp
        odh-engine/src/files/formats/iff/chunks/SPR2.cpp)
    target_compile_definitions(odh-vita-sprite-runs-contract PRIVATE ODH_VITA_SPRITE_RUN_TEST)
    target_link_libraries(odh-vita-sprite-runs-contract PRIVATE odh_engine)
    add_test(NAME vita-sprite-runs-contract COMMAND odh-vita-sprite-runs-contract)
    add_executable(odh-vita-zoom-light-masks tests/vita_zoom_light_masks.cpp
        odh-engine/src/world/utils/TS1LightMap.cpp)
    target_compile_definitions(odh-vita-zoom-light-masks PRIVATE ODH_VITA_TERRAIN_STRIPS
        TS1LightMap=PortableLightMapContract)
    target_link_libraries(odh-vita-zoom-light-masks PRIVATE odh_engine)
    add_test(NAME vita-zoom-light-masks COMMAND odh-vita-zoom-light-masks)
    add_executable(odh-vita-zoom-images tests/vita_zoom_images.cpp)
    target_compile_definitions(odh-vita-zoom-images PRIVATE ODH_VITA_TERRAIN_STRIPS)
    target_include_directories(odh-vita-zoom-images PRIVATE odh-engine/src platform/vita)
    target_compile_features(odh-vita-zoom-images PRIVATE cxx_std_20)
    add_test(NAME vita-zoom-images COMMAND odh-vita-zoom-images)
  endif()
  add_executable(odh-engine-link-contract tests/engine_link_contract.cpp)
  target_link_libraries(odh-engine-link-contract PRIVATE odh_engine)
  add_test(NAME engine-link-contract COMMAND odh-engine-link-contract)
  # Manual fixture requires a licensed data root and an isolated prepared house69.
  # It is deliberately not a default CTest/commercial-data dependency.
  add_executable(odh-spellbook-progress-contract tests/spellbook_progress_contract.cpp)
  target_link_libraries(odh-spellbook-progress-contract PRIVATE odh_engine)
  add_test(NAME spellbook-progress-contract COMMAND odh-spellbook-progress-contract)
  add_executable(odh-help-queue-fixture tests/help_queue_fixture.cpp)
  target_link_libraries(odh-help-queue-fixture PRIVATE odh_engine)
  add_executable(odh-dialog-art-contract tests/dialog_art_contract.cpp)
  target_link_libraries(odh-dialog-art-contract PRIVATE odh_engine)
  add_test(NAME dialog-art-contract COMMAND odh-dialog-art-contract)
  if(ODH_BUILD_DESKTOP)
    add_executable(odh-desktop-pie-pointer tests/desktop_pie_pointer.cpp)
    target_link_libraries(odh-desktop-pie-pointer PRIVATE odh_engine)
    add_test(NAME desktop-pie-pointer COMMAND odh-desktop-pie-pointer)
    add_executable(odh-desktop-pie-head-motion tests/desktop_pie_head_motion.cpp)
    target_compile_features(odh-desktop-pie-head-motion PRIVATE cxx_std_17)
    target_include_directories(odh-desktop-pie-head-motion PRIVATE odh-engine/src)
    add_test(NAME desktop-pie-head-motion COMMAND odh-desktop-pie-head-motion)
    add_executable(odh-desktop-cursor-refresh tests/desktop_cursor_refresh.cpp)
    target_compile_features(odh-desktop-cursor-refresh PRIVATE cxx_std_17)
    target_include_directories(odh-desktop-cursor-refresh PRIVATE odh-engine/src)
    add_test(NAME desktop-cursor-refresh COMMAND odh-desktop-cursor-refresh)
    add_executable(odh-desktop-pointer-cancellation tests/desktop_pointer_cancellation.cpp)
    target_link_libraries(odh-desktop-pointer-cancellation PRIVATE odh_engine)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
      target_compile_options(odh-desktop-pointer-cancellation PRIVATE -g0)
      target_link_options(odh-desktop-pointer-cancellation PRIVATE -Wl,--strip-debug)
    endif()
    add_test(NAME desktop-pointer-cancellation COMMAND odh-desktop-pointer-cancellation)
    add_executable(odh-desktop-input-sequence tests/desktop_input_sequence.cpp)
    target_compile_features(odh-desktop-input-sequence PRIVATE cxx_std_17)
    target_include_directories(odh-desktop-input-sequence PRIVATE
      "${ODH_ENGINE_SOURCE_ROOT}" "${CMAKE_CURRENT_SOURCE_DIR}/platform/desktop")
    add_test(NAME desktop-input-sequence COMMAND odh-desktop-input-sequence)
  endif()
endif()
