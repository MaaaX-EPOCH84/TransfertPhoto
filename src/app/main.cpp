#include "main_frame.hpp"

#include <wx/app.h>
#include <wx/image.h>

namespace {

class App final : public wxApp {
public:
    bool OnInit() override
    {
        if (!wxApp::OnInit())
            return false;
        // Le décodeur JPEG des vignettes.
        wxInitAllImageHandlers();
        // Pas une fuite : wxWidgets possède les fenêtres de premier niveau et les détruit à la fermeture.
        auto* frame = new transfertphoto::app::MainFrame();
        frame->Show();
        return true;
    }
};

} // namespace

wxIMPLEMENT_APP(App);
