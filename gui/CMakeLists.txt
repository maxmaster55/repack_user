cmake_minimum_required(VERSION 3.21)
project(repack_user_gui LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 REQUIRED COMPONENTS Gui Qml Quick QuickControls2)
qt_standard_project_setup(REQUIRES 6.8)

qt_add_executable(repack_user-gui main.cpp backend.cpp backend.h)
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(repack_user-gui
    URI RepackUser
    QML_FILES
        qml/Main.qml qml/Theme.qml qml/Steps.qml qml/Btn.qml qml/Bar.qml qml/Txt.qml
        qml/ChoosePage.qml qml/UnpackPage.qml qml/FinishPage.qml
)
target_link_libraries(repack_user-gui PRIVATE Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2)
install(TARGETS repack_user-gui)
install(FILES repack_user.desktop DESTINATION share/applications)
